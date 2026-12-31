//===- RedundantWakeupAnalysis.cpp - Wakeups without effect ---------------===//

#include "talos/Analysis/RedundantWakeupAnalysis.h"
#include "talos/Analysis/ActivationMemoryAnalysis.h"
#include "talos/Analysis/ActivationPreparation.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/DemandedBitAnalysis.h"
#include "talos/Analysis/ObserverWriteAnalysis.h"
#include "talos/Analysis/OverlapIndex.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/SimulationEffectAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

using namespace mlir;
namespace talos::analysis {
namespace {
using Memory = ActivationMemoryAnalysis;

bool isStorage(uint64_t root) { return !(root & Memory::netRootTag); }

/// Combinational processes, and the processes of ports. Each runs at time zero
/// without waiting first (9.2.2.2, 9.2.2.3, 10.3.2).
bool isCombinational(sim::EntryKind kind) {
  return kind == sim::EntryKind::AlwaysComb ||
         kind == sim::EntryKind::AlwaysLatch ||
         kind == sim::EntryKind::Continuous ||
         kind == sim::EntryKind::PortInput ||
         kind == sim::EntryKind::PortOutput;
}

/// The references that the only wait of a process watches for any change. None
/// if it has another wait or watches for something else.
SmallVector<Value> getChangeWatches(sim::SimFuncOp function) {
  Operation *wait = nullptr;
  bool single = true;
  function.walk([&](Operation *op) {
    if (!sim::isSuspensionOp(op))
      return;
    single &= !wait;
    wait = op;
  });
  if (!wait || !single || schedule::has<schedule::Field::ConditionWait>(wait))
    return {};
  auto inActive = [](sim::EventRegionAttr region) {
    return !region || region.getValue() == sim::EventRegion::Active;
  };
  if (auto change = dyn_cast<sim::SimSuspendChangeOp>(wait)) {
    if (inActive(change.getResumeRegionAttr()))
      return {change.getWatched()};
  } else if (auto any = dyn_cast<sim::SimSuspendAnyOp>(wait)) {
    if (inActive(any.getResumeRegionAttr()) &&
        llvm::all_of(any.getEdges(), [](int32_t edge) {
          return edge == static_cast<int32_t>(sim::EdgeKind::Change);
        }))
      return SmallVector<Value>(any.getWatched());
  }
  return {};
}
} // namespace

std::optional<Ranges> getDemandedReads(sim::SimFuncOp function,
                                       const HandleFacts &facts) {
  SmallVector<Operation *> loads;
  bool known = true;
  function.walk([&](Operation *op) {
    if (isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op))
      loads.push_back(op);
    else if (!isMemoryEffectFree(op) && !sim::isSuspensionOp(op) &&
             op != function &&
             !isa<sim::SimRefStoreOp, sim::SimDriverDriveOp,
                  sim::SimRefAllocOp>(op) &&
             !op->hasTrait<OpTrait::IsTerminator>())
      known = false;
  });
  if (!known)
    return std::nullopt;
  std::optional<DemandedBitAnalysis> demands;
  Ranges reads;
  for (Operation *load : loads) {
    auto fact = facts.find(load->getOperand(0));
    if (fact == facts.end())
      return std::nullopt;
    if (fact->second.resource == schedule::ComputeResourceKind::Local)
      continue;
    if (!fact->second.descriptor)
      return std::nullopt;
    auto root =
        Memory::getRoot(fact->second.resource, *fact->second.descriptor);
    if (!root)
      return std::nullopt;
    uint64_t low = fact->second.low, width = fact->second.width;
    Value value = load->getResult(0);
    const APInt *mask = nullptr;
    if (!fact->second.dynamic && width > 1 &&
        sim::getPackedWidth(value.getType()) == width) {
      if (!demands)
        demands.emplace(function);
      mask = demands->get(value);
    }
    if (!mask || mask->getBitWidth() != width) {
      reads.push_back({*root, low, width});
      continue;
    }
    for (unsigned bit = 0; bit != width;) {
      APInt rest = mask->lshr(bit);
      if (rest.isZero())
        break;
      bit += rest.countr_zero();
      unsigned count = mask->lshr(bit).countr_one();
      reads.push_back({*root, low + bit, count});
      bit += count;
    }
  }
  normalize(reads);
  return reads;
}

RedundantWakeupAnalysis::RedundantWakeupAnalysis(
    sim::SimDesignOp design, const HandleDataflowAnalysis &handles,
    const StorageAccessInventory &inventory, bool valuesObserved)
    : design(design), handles(handles), inventory(inventory),
      valuesObserved(valuesObserved) {
  bool foreign = false, overrides = false, dumps = false;
  design.walk([&](Operation *op) {
    foreign |= mayRunForeignDesignCode(op);
    // A force or a procedural continuous assignment can take effect and end
    // without a change that the process waits for (10.6).
    overrides |= isa<sim::SimOverrideOp, sim::SimDynamicOverrideOp,
                     sim::SimReleaseOverrideOp>(op);
    dumps |= op->getName().getStringRef().starts_with("simulation.dump.");
    if (auto net = dyn_cast<sim::SimNetDeclOp>(op))
      nets.try_emplace(net.getId(), net);
    else if (auto connection = dyn_cast<sim::SimNetConnectDeclOp>(op))
      connectedNets.insert_range(ArrayRef<uint64_t>{connection.getLhsNetId(),
                                                    connection.getRhsNetId()});
    else if (auto pass = dyn_cast<sim::SimPassSwitchDeclOp>(op))
      connectedNets.insert_range(
          ArrayRef<uint64_t>{pass.getLhsNetId(), pass.getRhsNetId()});
  });
  this->valuesObserved |= dumps;
  if (overrides)
    unsupported = "a force or release in the design";
  else if (!inventory.isValid())
    unsupported = "unknown writes in the design";
  else if (foreign && DPIEffectAnalysis(design).anyCallMayAccessDesign())
    unsupported = "foreign code may access the design";
  // An expression that a wait evaluates runs while a process stores a value.
  // What it writes changes while that process does not wait yet, and only a
  // later run for another reason would show the new value.
  else if (ObserverWriteAnalysis(design, handles).any())
    unsupported = "an awaited expression may write";
}

RedundantWakeupAnalysis::~RedundantWakeupAnalysis() = default;

/// Whether `driver` is a contribution to a net that only this process updates.
bool RedundantWakeupAnalysis::ownsDriver(sim::SimFuncOp function,
                                         Value driver) const {
  while (
      isa_and_nonnull<sim::SimDriverExtractOp, sim::SimDriverSubelementOp,
                      sim::SimDriverArrayElementOp, sim::SimDriverDynExtractOp>(
          driver.getDefiningOp()))
    driver = driver.getDefiningOp()->getOperand(0);
  if (auto argument = dyn_cast<BlockArgument>(driver)) {
    if (argument.getOwner() != &function.getBody().front())
      return false;
    driver =
        inventory.getInstance(function).getOperand(argument.getArgNumber());
    if (!driver.hasOneUse())
      return false;
  }
  auto handle = driver.getDefiningOp<sim::SimContextDriverOp>();
  return handle && inventory.getDriverHandleCount(handle.getId()) == 1;
}

void RedundantWakeupAnalysis::prove(sim::SimFuncOp function,
                                    Process &process) const {
  auto fail = [&](StringRef reason) { process.failure = reason; };
  if (!isCombinational(function.getEntryKind()) ||
      function.getHomeRegion() != sim::EventRegion::Active)
    return fail("not a combinational process");
  sim::SimSpawnOp instance = inventory.getInstance(function);
  // Another process could stop this one or wait for it through its handle.
  if (!instance || !instance.getProcess().use_empty() ||
      !inventory.hasMatchingBindings(function))
    return fail("not started exactly once");
  SmallVector<Value> watched = getChangeWatches(function);
  if (watched.empty())
    return fail("not a single wait for changes");
  const HandleFacts &facts = inventory.getFacts(function);
  Ranges watches;
  for (Value watch : watched) {
    auto found = facts.find(watch);
    auto span = sim::getProvenanceSpan(watch.getType());
    if (found == facts.end() || !found->second.descriptor ||
        found->second.dynamic || !span || found->second.width != *span)
      return fail("waits for an unknown object");
    auto root =
        Memory::getRoot(found->second.resource, *found->second.descriptor);
    if (!root)
      return fail("waits for an unknown object");
    watches.push_back({*root, found->second.low, found->second.width});
  }
  normalize(watches);
  // The view has the operations of one run. There is none if the first run
  // differs from the later ones: a process that waits first would run for the
  // first time after a change of any bit that it waits for.
  PreparedActivation activation = prepareActivation(function);
  if (!activation.isValid())
    return fail("no equal runs at time zero and later");
  Memory memory(activation.getFunction(), handles, /*maximumPartitions=*/65536,
                Memory::DependencyMode::Accesses, activation.getSymbolTable());
  if (!memory.isValid())
    return fail("does more than assign signals");
  if (memory.hasMixedPrivateWrites())
    return fail("writes an unknown object");
  Ranges inputs(memory.getLiveIns());
  if (auto demanded = getDemandedReads(function, facts))
    inputs = intersect(inputs, *demanded);
  ArrayRef<Range> writes = memory.getMayWrites();
  if (!intersect(inputs, writes).empty())
    return fail("reads what it writes");
  if (!subtract(inputs, watches).empty())
    return fail("reads what it does not wait for");
  bool readsConnected = false, drives = false, drivesConnected = false;
  for (const Range &input : inputs) {
    if (isStorage(input.root)) {
      auto variable = inventory.getDeclaration(input.root);
      if (!variable || variable.getLifetime() != sim::Lifetime::Design ||
          !(isPlainValueType(variable.getType()) ||
            isa<FloatType>(variable.getType())))
        return fail("reads an object without fixed bits");
      continue;
    }
    readsConnected |= connectedNets.contains(input.root & ~Memory::netRootTag);
  }
  for (const Range &write : writes) {
    if (isStorage(write.root)) {
      auto variable = inventory.getDeclaration(write.root);
      // A real can hold a value that is not equal to itself, so a store of
      // the same value may count as a change.
      if (!variable || variable.getLifetime() != sim::Lifetime::Design ||
          !isPlainValueType(variable.getType()))
        return fail("writes an object without fixed bits");
      auto observability = variable.getObservability();
      if (observability &&
          *observability ==
              schedule::ComputeObservabilityKind::ExternallyWritable)
        return fail("another writer");
      if (inventory.hasOtherWriter(
              write.root, write.low, write.width, [&](Operation *op) {
                return op->getParentOfType<sim::SimFuncOp>() == function;
              }))
        return fail("another writer");
      continue;
    }
    uint64_t id = write.root & ~Memory::netRootTag;
    auto net = nets.lookup(id);
    drives = true;
    drivesConnected |= connectedNets.contains(id);
    // A new drive can cancel or restart a change that is still under way
    // (10.3.3, 28.16), and a resolution function is user code (6.6.7).
    if (!net || net.getPropagationDelays() || net.getNettype() ||
        !isPlainValueType(net.getType()))
      return fail("drives a net with a delay or a resolution function");
  }
  // A drive changes all nets that are connected to its net at once (23.3.3.7,
  // 28.8). The process would miss a change of its own input.
  if (readsConnected && drivesConnected)
    return fail("reads what it writes");
  if (drives && function
                    .walk([&](sim::SimDriverDriveOp drive) {
                      return ownsDriver(function, drive.getDriver())
                                 ? WalkResult::advance()
                                 : WalkResult::interrupt();
                    })
                    .wasInterrupted())
    return fail("another writer");
  process.inputs = std::move(inputs);
  llvm::append_range(process.repeated, memory.getRepeatedWrites());
}

void RedundantWakeupAnalysis::analyze(ArrayRef<sim::SimFuncOp> functions) {
  if (!unsupported.empty())
    return;
  // Without a run of one process, a process that waits for its intermediate
  // values does not run either. Prove the same for that process and for all
  // that follow from it. Many processes can wait for a variable that many
  // write, so each wait and each written range is taken from an index of its
  // variable when it is found for the first time, and pairs are never listed.
  DenseMap<uint64_t, OverlapIndex<Operation *>> waits, producers;
  DenseMap<Operation *, Ranges> watched;
  SmallVector<Operation *> exposed;
  SmallVector<sim::SimFuncOp> pending(functions);
  auto isObserved = [&](const Range &range) {
    auto variable = isStorage(range.root) ? inventory.getDeclaration(range.root)
                                          : sim::SimStorageDeclOp();
    return !variable || valuesObserved ||
           inventory.hasOtherObserver(range.root) ||
           sim::hasTransitionObservers(variable);
  };
  while (!pending.empty()) {
    SmallVector<std::pair<sim::SimFuncOp, Process *>> round;
    for (sim::SimFuncOp function : pending) {
      auto [entry, inserted] = processes.try_emplace(function);
      if (!inserted)
        continue;
      entry->second = std::make_unique<Process>();
      round.push_back({function, entry->second.get()});
    }
    pending.clear();
    parallelForChunked(design.getContext(), round.size(), [&](size_t index) {
      prove(round[index].first, *round[index].second);
    });
    for (auto [function, process] : round) {
      process->exposed = process->failure.empty() &&
                         llvm::any_of(process->repeated, isObserved);
      if (process->exposed || !process->failure.empty()) {
        exposed.push_back(function);
        continue;
      }
      for (const Range &range : process->repeated) {
        producers[range.root].add(range.low, range.width, function);
        auto [entry, inserted] = waits.try_emplace(range.root);
        if (inserted) {
          for (const auto &[wait, fact] : inventory.getChangeWaits(range.root))
            entry->second.add(fact.low, fact.width, wait);
          entry->second.finish();
        }
        entry->second.take(
            range.low, range.width,
            [&](uint64_t low, uint64_t width, Operation *wait) {
              auto waiter = wait->getParentOfType<sim::SimFuncOp>();
              watched[waiter].push_back({range.root, low, width});
              pending.push_back(waiter);
            });
      }
    }
  }
  for (auto &[root, index] : producers)
    index.finish();
  while (!exposed.empty())
    for (const Range &range : watched.lookup(exposed.pop_back_val()))
      producers.find(range.root)
          ->second.take(range.low, range.width,
                        [&](uint64_t, uint64_t, Operation *producer) {
                          Process &process = *processes.find(producer)->second;
                          if (process.exposed)
                            return;
                          process.exposed = true;
                          exposed.push_back(producer);
                        });
}

StringRef RedundantWakeupAnalysis::getReason(sim::SimFuncOp function) const {
  if (!unsupported.empty())
    return unsupported;
  auto found = processes.find(function);
  if (found == processes.end())
    return "not analyzed";
  if (!found->second->failure.empty())
    return found->second->failure;
  return found->second->exposed ? "an intermediate value can be seen" : "";
}

const Ranges *RedundantWakeupAnalysis::getInputs(sim::SimFuncOp process) const {
  return getReason(process).empty() ? &processes.find(process)->second->inputs
                                    : nullptr;
}
} // namespace talos::analysis
