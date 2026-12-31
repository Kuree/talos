//===- SleepUnwrittenSamples.cpp - Samples of unwritten variables ---------===//
//
// With --vpi=full a client can write a variable that the design only
// initializes (IEEE 1800-2023 38.34), so its histories (16.9.3) and `$sampled`
// copies (16.5.1) cannot be constants. They change only after such a write.
// Until then a clock edge assigns nothing, and the process that publishes the
// copies does not run as each time step begins.
//
// This is correct for every variable. That the design does not write it only
// decides that it is worth its cost: after a change the process asks the
// runtime for the next time step, which ends the generated clock loop.
//
//===----------------------------------------------------------------------===//

#include "SleepUnwrittenSamples.h"

#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SetVector.h"

using namespace mlir;

namespace talos {
namespace {

/// Who writes each variable after the initialization.
struct Writers {
  DenseMap<uint64_t, llvm::SmallPtrSet<Operation *, 2>> functions;
  /// A write whose variable is not known.
  bool unknown = false;

  bool any(uint64_t variable) const { return functions.contains(variable); }
  bool only(uint64_t variable, sim::SimFuncOp function) const {
    auto found = functions.find(variable);
    return found == functions.end() || (found->second.size() == 1 &&
                                        found->second.contains(function));
  }
};

std::optional<uint64_t> getVariable(const analysis::HandleFacts &facts,
                                    Value reference) {
  auto found = facts.find(reference);
  if (found == facts.end() || !found->second.descriptor ||
      found->second.resource != schedule::ComputeResourceKind::Storage)
    return std::nullopt;
  return *found->second.descriptor;
}

bool isLocalStorage(Value reference) {
  while (isa_and_nonnull<sim::SimRefSubelementOp, sim::SimRefExtractOp,
                         sim::SimRefArrayElementOp, sim::SimRefDynExtractOp>(
      reference.getDefiningOp()))
    reference = reference.getDefiningOp()->getOperand(0);
  return reference.getDefiningOp<sim::SimRefAllocOp>() != nullptr;
}

Writers collectWriters(sim::SimDesignOp design) {
  Writers writers;
  SymbolTable symbols(design);
  // The initializers that only the root calls run before any process (6.8).
  DenseMap<StringAttr, unsigned> uses;
  if (auto all = SymbolTable::getSymbolUses(&design.getBody()))
    for (SymbolTable::SymbolUse use : *all)
      ++uses[use.getSymbolRef().getRootReference()];
  DenseSet<StringAttr> initializers;
  auto functions = design.getBody().front().getOps<sim::SimFuncOp>();
  for (sim::SimFuncOp function : functions)
    if (function.getEntryKind() == sim::EntryKind::RootInitializer)
      function.walk([&](sim::SimCallOp call) {
        StringAttr callee = call.getCalleeAttr().getAttr();
        if (uses.lookup(callee) == 1)
          initializers.insert(callee);
      });
  for (sim::SimFuncOp function : functions) {
    if (function.isExternal() ||
        function.getEntryKind() == sim::EntryKind::RootInitializer ||
        initializers.contains(function.getSymNameAttr()))
      continue;
    std::optional<analysis::HandleFacts> facts;
    function.walk([&](Operation *operation) {
      if (isa<sim::SimRefLoadOp, sim::SimSampledReadOp, sim::SimSpawnOp,
              sim::SimObserverBindOp>(operation) ||
          isMemoryEffectFree(operation))
        return;
      sim::SimFuncOp callee;
      if (auto call = dyn_cast<sim::SimCallOp>(operation))
        callee = symbols.lookup<sim::SimFuncOp>(call.getCallee());
      else if (auto call = dyn_cast<sim::SimTaskCallOp>(operation))
        callee = symbols.lookup<sim::SimFuncOp>(call.getCallee());
      else if (sim::isSuspensionOp(operation))
        return;
      for (auto [index, operand] : llvm::enumerate(operation->getOperands())) {
        if (!isa<sim::RefType>(operand.getType()) || isLocalStorage(operand))
          continue;
        // The body of the called function shows what it does with a variable
        // that its argument names.
        if (callee && !callee.isExternal() && index < callee.getNumArguments() &&
            callee.getArgAttr(index,
                              sim::metadata::DescriptorId::getNameStr()))
          continue;
        if (!facts)
          facts = analysis::deriveHandleFacts(function);
        if (auto variable = getVariable(*facts, operand)) {
          writers.functions[*variable].insert(function);
          continue;
        }
        // The caller counts as the writer of what it passes by reference.
        auto fact = facts->find(operand);
        writers.unknown |= fact == facts->end() || !fact->second.formal;
      }
    });
  }
  return writers;
}

/// Copies operations of a process to another block, with each value that they
/// need.
class ValueCopier {
public:
  explicit ValueCopier(OpBuilder &builder) : builder(builder) {}

  static bool canCopy(Value value) {
    if (isa<BlockArgument>(value))
      return value.getParentBlock()->isEntryBlock();
    Operation *operation = value.getDefiningOp();
    if (!isa<sim::SimSampledReadOp>(operation) &&
        (operation->getNumRegions() || !isMemoryEffectFree(operation)))
      return false;
    return llvm::all_of(operation->getOperands(), canCopy);
  }

  Value copy(Value value) {
    if (isa<BlockArgument>(value))
      return value;
    if (Value known = mapping.lookupOrNull(value))
      return known;
    Operation *operation = value.getDefiningOp();
    for (Value operand : operation->getOperands())
      (void)copy(operand);
    builder.clone(*operation, mapping);
    return mapping.lookup(value);
  }

private:
  OpBuilder &builder;
  IRMapping mapping;
};

bool canCompare(Type type) {
  return isa<FloatType>(type) || sim::getPackedWidth(type);
}

Value emitDiffers(OpBuilder &builder, Location loc, Value lhs, Value rhs) {
  if (auto real = dyn_cast<FloatType>(lhs.getType())) {
    Type bits = builder.getIntegerType(real.getWidth());
    lhs = arith::BitcastOp::create(builder, loc, bits, lhs);
    rhs = arith::BitcastOp::create(builder, loc, bits, rhs);
  }
  return sim::createValuesDiffer(builder, loc, lhs, rhs);
}

/// A process that waits at one place, for a clock edge or for the step.
struct Keeper {
  sim::SimFuncOp function;
  Operation *wait = nullptr;
  SmallVector<sim::SimSampledReadOp> reads;
  SmallVector<sim::SimNBAEnqueueOp> updates;
  /// What the process writes.
  llvm::SmallSetVector<uint64_t, 4> targets;
  /// The variables of `reads` that it does not write, and the references that
  /// it can watch.
  llvm::SmallSetVector<uint64_t, 4> sources;
  llvm::SmallSetVector<Value, 4> watched;
};

/// Whether each run of the process depends on nothing but sampled values and
/// what the process itself writes.
std::optional<Keeper> matchKeeper(sim::SimFuncOp function) {
  if (function.isExternal() || !function->hasAttr("internal") ||
      function.getEntryKind() != sim::EntryKind::Always ||
      function.getBody().empty())
    return std::nullopt;
  Keeper keeper;
  keeper.function = function;
  analysis::HandleFacts facts;
  SmallVector<Value> loads;
  for (Block &block : function.getBody())
    for (Operation &operation : block) {
      if (sim::isSuspensionOp(&operation)) {
        if (keeper.wait || !block.getArguments().empty() ||
            !llvm::hasSingleElement(block) ||
            !isa<sim::SimSuspendEdgeOp, sim::SimSuspendChangeOp>(operation) ||
            operation.getNumOperands() != 1)
          return std::nullopt;
        keeper.wait = &operation;
        continue;
      }
      if (isa<cf::BranchOp, cf::CondBranchOp>(operation))
        continue;
      if (auto read = dyn_cast<sim::SimSampledReadOp>(operation)) {
        if (!canCompare(read.getType()) ||
            !isa<sim::RefType>(read.getSource().getType()) ||
            !ValueCopier::canCopy(read.getSource()))
          return std::nullopt;
        keeper.reads.push_back(read);
        continue;
      }
      Value target;
      if (auto update = dyn_cast<sim::SimNBAEnqueueOp>(operation)) {
        if (update.getDelay() || !canCompare(update.getValue().getType()) ||
            !ValueCopier::canCopy(update.getValue()) ||
            !ValueCopier::canCopy(update.getDestination()))
          return std::nullopt;
        keeper.updates.push_back(update);
        target = update.getDestination();
      } else if (auto store = dyn_cast<sim::SimRefStoreOp>(operation)) {
        target = store.getReference();
      } else if (auto load = dyn_cast<sim::SimRefLoadOp>(operation)) {
        loads.push_back(load.getReference());
        continue;
      } else if (!isMemoryEffectFree(&operation)) {
        return std::nullopt;
      } else {
        continue;
      }
      if (facts.empty())
        facts = analysis::deriveHandleFacts(function);
      auto variable = getVariable(facts, target);
      if (!variable)
        return std::nullopt;
      keeper.targets.insert(*variable);
    }
  if (!keeper.wait || keeper.reads.empty() || keeper.targets.empty())
    return std::nullopt;
  for (sim::SimSampledReadOp read : keeper.reads) {
    auto variable = getVariable(facts, read.getSource());
    if (!variable)
      return std::nullopt;
    if (keeper.targets.contains(*variable))
      continue;
    keeper.sources.insert(*variable);
    keeper.watched.insert(read.getSource());
  }
  if (keeper.watched.empty() || !llvm::all_of(loads, [&](Value load) {
        auto variable = getVariable(facts, load);
        return variable && keeper.targets.contains(*variable);
      }))
    return std::nullopt;
  return keeper;
}

/// Whether an assignment of the process changes its register.
Value emitMoves(OpBuilder &builder, Keeper &keeper, ValueCopier &values) {
  Value moves;
  for (sim::SimNBAEnqueueOp update : keeper.updates) {
    Location loc = update.getLoc();
    Value next = values.copy(update.getValue());
    Value kept =
        sim::SimRefLoadOp::create(builder, loc, next.getType(),
                                  values.copy(update.getDestination()));
    Value differs = emitDiffers(builder, loc, kept, next);
    moves = moves ? arith::OrIOp::create(builder, loc, moves, differs)
                        .getResult()
                  : differs;
  }
  return moves;
}

/// Skips the assignments of a sampler that would change nothing.
void guardUpdates(Keeper &keeper) {
  Block *wait = keeper.wait->getBlock();
  Block *run = keeper.wait->getSuccessor(0);
  Location loc = keeper.wait->getLoc();
  Block *update = run->splitBlock(run->begin());
  auto builder = OpBuilder::atBlockEnd(run);
  ValueCopier values(builder);
  Value moves = emitMoves(builder, keeper, values);
  cf::CondBranchOp::create(builder, loc, moves, update, wait);
  keeper.function.removeEffectSummaryAttr();
}

/// The publisher waits for a change of a source instead of each time step. A
/// source whose present value is not its sampled value has another sampled
/// value in the next step (16.5.1), so the process asks for that step. A run
/// in the middle of a step repeats what the beginning of the step did.
void waitForSources(Keeper &keeper) {
  sim::SimFuncOp function = keeper.function;
  Operation *wait = keeper.wait;
  Location loc = wait->getLoc();
  Block *waiting = wait->getBlock();
  auto *test = new Block, *ask = new Block;
  waiting->replaceAllUsesWith(test);
  function.getBody().push_back(test);
  function.getBody().push_back(ask);

  auto builder = OpBuilder::atBlockEnd(test);
  ValueCopier values(builder);
  Value unsettled;
  for (sim::SimSampledReadOp read : keeper.reads) {
    Value sampled = values.copy(read.getResult());
    Value present = sim::SimRefLoadOp::create(builder, loc, read.getType(),
                                              values.copy(read.getSource()));
    Value differs = emitDiffers(builder, loc, present, sampled);
    unsettled = unsettled ? arith::OrIOp::create(builder, loc, unsettled,
                                                 differs)
                                .getResult()
                          : differs;
  }
  cf::CondBranchOp::create(builder, loc, unsettled, ask, waiting);
  Value step = wait->getOperand(0);
  builder.setInsertionPointToEnd(ask);
  sim::SimTimeStepNotifyOp::create(builder, loc, step, /*once=*/true);
  cf::BranchOp::create(builder, loc, waiting);

  builder.setInsertionPoint(wait);
  ValueCopier references(builder);
  SmallVector<Value> watched{step};
  for (Value reference : keeper.watched)
    watched.push_back(references.copy(reference));
  SmallVector<int32_t> edges(watched.size(),
                             static_cast<int32_t>(sim::EdgeKind::Change));
  auto change = cast<sim::SimSuspendChangeOp>(wait);
  sim::SimSuspendAnyOp::create(builder, loc, watched,
                               builder.getDenseI32ArrayAttr(edges),
                               change.getSiteAttr(),
                               change.getResumeRegionAttr(),
                               change.getContinuation());
  wait->erase();
  function.removeEffectSummaryAttr();
}

} // namespace

void sleepUnwrittenSamples(sim::SimDesignOp design) {
  sim::SimTimeStepNotifyOp notify;
  SmallVector<sim::SimContextStorageOp> storages;
  design.walk([&](Operation *operation) {
    if (auto found = dyn_cast<sim::SimTimeStepNotifyOp>(operation))
      notify = found;
    else if (auto storage = dyn_cast<sim::SimContextStorageOp>(operation))
      storages.push_back(storage);
  });
  SmallVector<Keeper, 0> samplers;
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>())
    if (auto keeper = matchKeeper(function);
        keeper && isa<sim::SimSuspendEdgeOp>(keeper->wait) &&
        !keeper->updates.empty())
      samplers.push_back(std::move(*keeper));
  if (!notify && samplers.empty())
    return;
  Writers writers = collectWriters(design);
  if (writers.unknown)
    return;

  // The registers of a history that sleeps change only after a write, too.
  DenseSet<uint64_t> unwritten;
  for (Keeper &sampler : samplers) {
    if (!llvm::all_of(sampler.targets, [&](uint64_t target) {
          return writers.only(target, sampler.function);
        }) ||
        !llvm::all_of(sampler.sources, [&](uint64_t source) {
          return !writers.any(source);
        }))
      continue;
    guardUpdates(sampler);
    unwritten.insert_range(sampler.targets);
  }

  // The process that publishes the copies as each time step begins. Another
  // process that waits for the step needs each step anyway.
  if (!notify)
    return;
  auto step = notify.getStep().getDefiningOp<sim::SimContextStorageOp>();
  if (!step)
    return;
  sim::SimSpawnOp spawn;
  for (sim::SimContextStorageOp storage : storages) {
    if (storage.getId() != step.getId())
      continue;
    for (Operation *user : storage->getUsers()) {
      if (user == notify)
        continue;
      if (spawn || !(spawn = dyn_cast<sim::SimSpawnOp>(user)))
        return;
    }
  }
  if (!spawn)
    return;
  auto publisher = design.lookupSymbol<sim::SimFuncOp>(spawn.getCalleeAttr());
  auto keeper = publisher ? matchKeeper(publisher) : std::nullopt;
  if (!keeper || !isa<sim::SimSuspendChangeOp>(keeper->wait) ||
      !keeper->updates.empty())
    return;
  auto watched = dyn_cast<BlockArgument>(keeper->wait->getOperand(0));
  auto spawned = watched ? spawn.getOperands()[watched.getArgNumber()]
                               .getDefiningOp<sim::SimContextStorageOp>()
                         : sim::SimContextStorageOp{};
  if (!spawned || spawned.getId() != step.getId())
    return;
  if (!llvm::all_of(keeper->sources, [&](uint64_t source) {
        return !writers.any(source) || unwritten.contains(source);
      }))
    return;
  waitForSources(*keeper);
  notify.erase();
}

} // namespace talos
