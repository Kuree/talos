#include "../SimulationToLLVMCoroutine/NativeHandleChain.h"
#include "../SimulationToLLVMCoroutine/SimulationLocalStorageLowering.h"
#include "NativePipeline.h"
#include "NativeRankTrial.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Dialect/Math/IR/Math.h"
#include "mlir/Dialect/SCF/IR/SCF.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/CallInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Transforms/RegionUtils.h"
#include "talos/Analysis/ContributionMirrorAnalysis.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/LocalStorageAnalysis.h"
#include "talos/Analysis/MonitorWatchAnalysis.h"
#include "talos/Analysis/NativeAOTAnalysis.h"
#include "talos/Analysis/NativeWordAnalysis.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/PeriodicClock.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/SimulationEffectAnalysis.h"
#include "talos/Analysis/StaticSpecializationAnalysis.h"
#include "talos/Analysis/StorageWriteAnalysis.h"
#include "talos/Analysis/SymbolUses.h"
#include "talos/Analysis/WaiterLoadAnalysis.h"
#include "talos/Conversion/Passes.h"
#include "talos/Dialect/Coverage/CoverageDialect.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Native/FallbackReport.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Native/NativeRuntimeEntries.h"
#include "talos/Dialect/Runtime/RuntimeABI.h"
#include "talos/Dialect/Runtime/RuntimeDialect.h"
#include "talos/Dialect/Runtime/RuntimeOps.h"
#include "talos/Dialect/SAIF/SAIFDialect.h"
#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHandle.h"
#include "llvm/ADT/EquivalenceClasses.h"
#include "llvm/ADT/SetOperations.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;
namespace talos::detail {
namespace {
void printEvalInventory(ArrayRef<NativeDirectFragment> owners) {
  unsigned tier1 = 0, tier2 = 0, checkpoints = 0;
  for (const auto &owner : owners) {
    if (owner.runtimeCheckpoint)
      ++checkpoints;
    else if (owner.tier2Convergence)
      ++tier2;
    else
      ++tier1;
  }
  llvm::errs() << "talos eval executor inventory: tier1=" << tier1
               << " tier2=" << tier2 << " runtime_checkpoints=" << checkpoints
               << '\n';
}

// Inspect the complete private activation before classifying any of its calls.
void markInlineWordImports(sim::SimFuncOp body) {
  if (!schedule::has<schedule::Field::EvalRawCaptures>(body) ||
      schedule::has<schedule::Field::EvalCheckpointOnly>(body))
    return;
  SmallVector<sim::SimDPICallOp> imports;
  auto supported = body.walk([&](Operation *op) {
    if (auto call = dyn_cast<sim::SimDPICallOp>(op)) {
      if (call.getIsTask() || call.getIsContext() ||
          !dpi::isWordSignature(call.getAbiSignature()))
        return WalkResult::interrupt();
      imports.push_back(call);
    } else if (auto check = dyn_cast<sim::SimStatusCheckOp>(op)) {
      if (!check.getStatus().getDefiningOp<sim::SimDPICallOp>())
        return WalkResult::interrupt();
    } else if (op != body &&
               !isa<cf::BranchOp, cf::CondBranchOp, sim::SimRefLoadOp,
                    sim::SimRefStoreOp, sim::SimNetReadOp,
                    sim::SimTerminationRequestedOp, sim::SimReturnOp>(op) &&
               (isa<CallOpInterface>(op) || !isMemoryEffectFree(op))) {
      return WalkResult::interrupt();
    }
    return WalkResult::advance();
  });
  if (!supported.wasInterrupted())
    for (auto call : imports)
      schedule::set<schedule::Field::EvalInlineWordImport>(
          call, UnitAttr::get(body.getContext()));
}

/// The signals that the disable iff predicates of a design read.
struct AssertionInputs {
  DenseSet<uint64_t> storage, nets;
  /// The only driver that reaches each net in `nets`, by its own identity.
  DenseMap<uint64_t, const NativeStateLayout::Driver *> drivers;

  /// Finds the driver of every net in `nets` and adds the nets that ports
  /// connect to it. Returns false if a net has no driver, or several, or one
  /// that does not cover it.
  bool collectDrivers(const NativeStateLayout &layout,
                      const analysis::HandleDataflowAnalysis &provenance);

  bool contains(schedule::ComputeResourceKind resource, uint64_t id) const {
    return (resource == schedule::ComputeResourceKind::Storage &&
            storage.contains(id)) ||
           (resource == schedule::ComputeResourceKind::Net &&
            nets.contains(id));
  }
};

// Nets that ports connect are one simulated net, whose drivers are the drivers
// of all of them (IEEE 1800-2023 23.3.3.7). With one strong driver for all bits
// of the net that a predicate reads, each drive gives every connected net its
// value and only then publishes the changes (SimulationDriverLowering.cpp). So
// no predicate sees two of them differ, and the drive is one write, just as
// for a net that no port connects.
bool AssertionInputs::collectDrivers(
    const NativeStateLayout &layout,
    const analysis::HandleDataflowAnalysis &provenance) {
  DenseMap<uint64_t, SmallVector<const NativeStateLayout::Driver *, 1>> owned;
  for (const auto &driver : layout.driverLayouts)
    owned[driver.netId].push_back(&driver);
  DenseMap<uint64_t, unsigned> widths;
  for (const auto &net : layout.netLayouts)
    widths[net.id] = net.width;
  const SmallVector<uint64_t> read(nets.begin(), nets.end());
  for (uint64_t net : read) {
    unsigned width = widths.lookup(net);
    const NativeStateLayout::Driver *only = nullptr;
    // Every bit has exactly one contribution, so a driver that is the only one
    // to reach any bit of the net covers it.
    auto add = [&](uint64_t member, uint64_t low, uint64_t size) {
      nets.insert(member);
      for (const auto *driver : owned.lookup(member)) {
        if (driver->drivenLow >= low + size ||
            low >= uint64_t(driver->drivenLow) + driver->drivenWidth)
          continue;
        if ((only && only != driver) || driver->drivenLow ||
            driver->drivenWidth != driver->width)
          return false;
        only = driver;
      }
      return true;
    };
    if (!layout.isolatedSingleDriverNets.contains(net)) {
      auto ranges = layout.connectedExclusiveDriverRanges.find(net);
      if (!width || ranges == layout.connectedExclusiveDriverRanges.end() ||
          ranges->second.front() != std::pair<uint64_t, uint64_t>(0, width))
        return false;
      for (const auto &alias :
           provenance.getExclusiveDriveAliases(net, 0, width))
        if (!add(alias.net, alias.low, alias.width))
          return false;
    }
    if (!add(net, 0, width) || !only)
      return false;
    drivers.try_emplace(only->id, only);
  }
  return true;
}

/// Whether `writer` is an activation of combinational logic, which runs in the
/// Active region from its first statement to its only wait, or the initializer
/// of static variables, which runs before every procedure (IEEE 1800-2023
/// 6.8). Fusion joins only the former, whatever process names the kernel.
bool isCombinationalOrInitializer(sim::SimFuncOp writer) {
  using Kind = sim::EntryKind;
  return !writer.isExternal() &&
         writer.getHomeRegion() == sim::EventRegion::Active &&
         (schedule::has<schedule::Field::EvalFusionGroup>(writer) ||
          llvm::is_contained({Kind::RootInitializer, Kind::Continuous,
                              Kind::PortInput, Kind::PortOutput,
                              Kind::PortInitialize, Kind::AlwaysComb},
                             writer.getEntryKind()));
}

/// Finds an operation of `writer` that may write an input of `inputs` without
/// publishing it before the next statement, or null.
///
/// A blocking store and an immediate drive write the state and then publish
/// it, before the next operation (IEEE 1800-2023 4.6, 4.9.1, 4.9.3). So at
/// each publication the state holds just the writes up to that statement,
/// whatever value they store, however many inputs one activation writes, and
/// also where a store writes only a slice of its variable: the other bits are
/// current as well. These do not:
/// - a nonblocking assignment, also as the store that takes its place, since
///   the updates of one time step are committed together;
/// - a drive that leaves the resolution of its net to a later operation, or
///   that only changes the contribution;
/// - an operation that writes through a reference in a way unknown here;
/// - any write of a process that is not `admitted`.
Operation *
findLateInputWrite(sim::SimFuncOp writer, const AssertionInputs &inputs,
                   const analysis::HandleDataflowAnalysis &provenance,
                   const SymbolTable &symbols, bool admitted,
                   SmallPtrSetImpl<Operation *> &visited) {
  if (!visited.insert(writer).second)
    return nullptr;
  auto facts = provenance.derive(writer);
  // An unresolved handle may name any input.
  auto mayNameInput = [&](Value handle) {
    if (isa<sim::DriverType>(handle.getType())) {
      auto driver = analysis::getStaticDriverID(handle);
      return !inputs.drivers.empty() &&
             (!driver || inputs.drivers.contains(*driver));
    }
    auto fact = facts.find(handle);
    if (fact == facts.end())
      return isa<sim::RefType, sim::ArgumentRefType, sim::NetType>(
          handle.getType());
    return !fact->second.descriptor ||
           inputs.contains(fact->second.resource, *fact->second.descriptor);
  };
  Operation *late = nullptr;
  writer.walk([&](Operation *op) {
    if (op == writer.getOperation() || isMemoryEffectFree(op) ||
        hasSingleEffect<MemoryEffects::Read>(op) || sim::isSuspensionOp(op) ||
        isa<sim::SimSpawnOp>(op)) // A new process has its own effects.
      return WalkResult::advance();
    // Whether a drive of an input covers its net and resolves it at once.
    auto drivesAtOnce = [&](Value driver, Value value) {
      auto target = analysis::getExactStaticDriverTarget(driver);
      auto width = sim::getPackedWidth(value.getType());
      const NativeStateLayout::Driver *whole =
          target ? inputs.drivers.lookup(target->id) : nullptr;
      return admitted && whole && !target->lowBit && width &&
             whole->width == *width &&
             !schedule::has<schedule::Field::DeferNetResolution>(op) &&
             !sim::has<sim::metadata::UserNetRawDrive>(op);
    };
    auto storesAtOnce = [&] {
      return admitted &&
             !schedule::has<schedule::Field::EvalNbaEquivalentStore>(op);
    };
    bool safe = true;
    if (auto store = dyn_cast<sim::SimRefStoreOp>(op)) {
      safe = !mayNameInput(store.getReference()) || storesAtOnce();
    } else if (auto copy = dyn_cast<sim::SimRefCopyOp>(op)) {
      safe = !mayNameInput(copy.getDestination()) || storesAtOnce();
    } else if (auto drive = dyn_cast<sim::SimDriverDriveOp>(op)) {
      safe = !mayNameInput(drive.getDriver()) ||
             drivesAtOnce(drive.getDriver(), drive.getValue());
    } else if (auto drive = dyn_cast<sim::SimDriverDriveChangedOp>(op)) {
      safe = !mayNameInput(drive.getDriver()) ||
             drivesAtOnce(drive.getDriver(), drive.getValue());
    } else if (isa<CallOpInterface, sim::SimTaskCallOp,
                   sim::SimClassDirectCallOp, sim::SimClassVirtualCallOp,
                   sim::SimClassVirtualTaskCallOp>(op) ||
               analysis::mayRunForeignDesignCode(op)) {
      // The statements of a called function run in place of the call. The
      // object of a virtual call selects its function, and foreign code may
      // call an exported one; neither is known here.
      StringRef name;
      if (auto call = dyn_cast<sim::SimCallOp>(op))
        name = call.getCallee();
      else if (auto call = dyn_cast<sim::SimClassDirectCallOp>(op))
        name = call.getCallee();
      auto callee = name.empty() ? sim::SimFuncOp{}
                                 : symbols.lookup<sim::SimFuncOp>(name);
      if (callee && !callee.isExternal()) {
        late = findLateInputWrite(callee, inputs, provenance, symbols, admitted,
                                  visited);
        return late ? WalkResult::interrupt() : WalkResult::advance();
      }
      safe = false;
    } else {
      safe = !isa<sim::SimPublicationBatchBeginOp>(op) &&
             llvm::none_of(op->getOperands(), mayNameInput);
    }
    if (safe)
      return WalkResult::advance();
    late = op;
    return WalkResult::interrupt();
  });
  return late;
}

/// A process, and the operation in it, that may write an input late.
struct LateInputWrite {
  sim::SimFuncOp writer;
  Operation *op = nullptr;
};

// Whether the predicates of all disable iff can read the state itself. The
// runtime evaluates them whenever an input is published (IEEE 1800-2023 9.4.2,
// 16.12; lrm-2023.txt:14750,28807), so every writer of an input must publish
// each write before the next one: see findLateInputWrite. A net must also have
// one contribution that covers it, so that a drive is a write of the resolved
// value (6.6.1; lrm-2023.txt:5342): see collectDrivers. Otherwise the runtime
// keeps an image of its own, which each publication brings up to date in
// source order.
// `late` is set where a known process prevents it.
bool publishesAssertionInputsInOrder(
    sim::SimDesignOp design, AssertionInputs inputs,
    const NativeStateLayout &layout,
    const analysis::HandleDataflowAnalysis &provenance, LateInputWrite &late) {
  if (inputs.storage.empty() && inputs.nets.empty())
    return false;
  const DenseSet<uint64_t> readNets = inputs.nets;
  if (!inputs.nets.empty()) {
    if (!inputs.collectDrivers(layout, provenance))
      return false;
    // A delayed contribution and a direct store of a resolved net are no
    // immediate drive. Reject either if it can reach a predicate input.
    auto complete = design.walk([&](Operation *op) {
      if (auto write = dyn_cast<sim::SimNetWriteOp>(op)) {
        auto owner = write->getParentOfType<sim::SimFuncOp>();
        if (!owner)
          return WalkResult::interrupt();
        auto fact = provenance.derive(owner).lookup(write.getNet());
        return fact.descriptor && !inputs.nets.contains(*fact.descriptor)
                   ? WalkResult::advance()
                   : WalkResult::interrupt();
      }
      if (!isa<sim::SimContinuousUpdateOp, sim::SimDriverDriveInertialOp,
               sim::SimDriverDriveInertialStrengthPairOp,
               sim::SimDriverDriveDelayedNetOp>(op))
        return WalkResult::advance();
      for (Value operand : op->getOperands())
        if (isa<sim::DriverType>(operand.getType())) {
          auto id = analysis::getStaticDriverID(operand);
          if (!id || inputs.drivers.contains(*id))
            return WalkResult::interrupt();
        }
      return WalkResult::advance();
    });
    if (complete.wasInterrupted())
      return false;
  }
  SymbolTable symbols(design);
  analysis::FormalEffectResolver formals(design, provenance);
  DenseSet<uint64_t> writtenStorage, writtenNets;
  DenseSet<Operation *> proven;
  for (Attribute node : design.getComputeGraphAttr().getNodes()) {
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(node);
    if (!fragment)
      continue;
    auto writer =
        symbols.lookup<sim::SimFuncOp>(fragment.getFunction().getValue());
    for (auto effect :
         fragment.getEffects().getAsRange<schedule::ComputeEffectAttr>()) {
      using Kind = schedule::ComputeEffectKind;
      using Resource = schedule::ComputeResourceKind;
      using Target = schedule::ComputeTargetKind;
      if (effect.getEffect() != Kind::Write &&
          effect.getEffect() != Kind::NBA && effect.getEffect() != Kind::Drive)
        continue;
      if (effect.getResource() == Resource::Unknown)
        return false;
      if (effect.getResource() != Resource::Storage &&
          (inputs.nets.empty() || effect.getResource() != Resource::Net))
        continue;
      bool writes = false, valid = true;
      auto check = [&](uint64_t id, schedule::ComputeEffectAttr actual) {
        if (!inputs.contains(actual.getResource(), id))
          return;
        writes = true;
        bool net = actual.getResource() == Resource::Net;
        (net ? writtenNets : writtenStorage).insert(id);
        valid &= !actual.getDeferred() &&
                 actual.getEffect() == (net ? Kind::Drive : Kind::Write);
      };
      if (effect.getTarget() == Target::Descriptor)
        check(effect.getDescriptor(), effect);
      else if (effect.getTarget() != Target::Formal ||
               !formals.resolve(fragment.getFunction().getAttr(), effect, check,
                                /*ignorePrivate=*/true))
        return false;
      if (!writes)
        continue;
      if (!writer)
        return false;
      if (valid && proven.contains(writer))
        continue;
      bool admitted = isCombinationalOrInitializer(writer);
      SmallPtrSet<Operation *, 4> visited;
      Operation *op = findLateInputWrite(writer, inputs, provenance, symbols,
                                         admitted, visited);
      if (op || !valid || !admitted) {
        late = {writer, op};
        return false;
      }
      proven.insert(writer);
    }
  }
  return writtenStorage.size() == inputs.storage.size() &&
         llvm::set_is_subset(readNets, writtenNets);
}

/// These waits are arbitrated after Active/Inactive/NBA by the runtime. In
/// particular a concurrent assertion samples in Preponed, evaluates in
/// Observed and schedules its action in Reactive (1800-2023 4.4.2, 16.5.1).
/// Never count such a runtime route as an executor of the Active closure.
bool hasRuntimeRegionWait(sim::SimFuncOp actor, uint32_t continuation) {
  if (actor.getHomeRegion() == sim::EventRegion::Reactive)
    return true;
  // A wait without a resume region resumes in its process's home region. No
  // generated body runs a continuation that resumes outside Active and
  // Inactive (analysis::resumesInEvalRegion), such as a wait on a clocking
  // block event in an Active process (IEEE 1800-2023 14.10). Nor does one run
  // any other continuation of an Active process with such a wait, such as for
  // `@(posedge clk); ##0` (14.11): an eval body starts from the one wait of
  // its process (MaterializeComputeFusion.cpp). The runtime owns them all.
  bool observedHome = actor.getHomeRegion() == sim::EventRegion::Observed;
  bool matched = false, runtime = true, late = false;
  for (Block &block : actor.getBody()) {
    Operation *wait = block.getTerminator();
    auto site = wait->getAttrOfType<schedule::ContinuationSiteAttr>("site");
    if (!site)
      continue;
    bool explicitRegion =
        static_cast<bool>(
            wait->getAttrOfType<sim::EventRegionAttr>("resume_region")) ||
        ::talos::schedule::has<::talos::schedule::Field::BlockEventClauses>(
            wait);
    late |= explicitRegion && !analysis::resumesInEvalRegion(wait);
    if (site.getId() != continuation)
      continue;
    runtime &=
        explicitRegion ? !analysis::resumesInEvalRegion(wait) : observedHome;
    matched = true;
  }
  return matched &&
         (runtime ||
          (late && actor.getHomeRegion() == sim::EventRegion::Active));
}

using analysis::classifyInitialBootstrapWait;
using analysis::InitialBootstrap;

std::optional<uint32_t> staticRoot(const NativeStateLayout &layout,
                                   schedule::ComputeResourceKind resource,
                                   uint64_t descriptor) {
  using Resource = schedule::ComputeResourceKind;
  if (resource != Resource::Storage && resource != Resource::Net)
    return std::nullopt;
  const auto &handles =
      resource == Resource::Net ? layout.nets : layout.storage;
  talos_rt_stable_handle_v1 handle{};
  if (!talos_rt_stable_handle_decode(handles.lookup(descriptor), &handle) ||
      handle.kind != TALOS_RT_STABLE_HANDLE_STATIC || handle.offset)
    return std::nullopt;
  return handle.id;
}

// A change on any input of a continuous assignment can update its
// contribution (IEEE 1800-2023 4.9.1). Index the actual generated drives,
// loads and event rows separately. A fused body can have several outputs,
// and a change of any watched input can run the entire body.
struct NetInputs {
  DenseMap<uint32_t, SmallVector<Operation *, 1>> drivers;
  DenseMap<Operation *, SmallVector<uint32_t, 2>> inputs;
  DenseSet<Operation *> unknown;
  DenseSet<uint32_t> stores;

  // Follow all watches together, through every contributor on either side
  // of a collapsed port (4.9.6, 23.3.3.7). Join whole roots even when two
  // different bits of one net connect to separate components.
  bool collect(const NativeStateLayout &layout, DenseSet<uint32_t> &roots) {
    DenseMap<uint32_t, SmallVector<uint32_t, 1>> connected;
    for (const auto &[canonical, component] : layout.connectivityComponents) {
      auto first = staticRoot(layout, schedule::ComputeResourceKind::Net,
                              canonical.first);
      if (!first)
        return false;
      for (const auto &bit : component) {
        auto other =
            staticRoot(layout, schedule::ComputeResourceKind::Net, bit.net);
        if (!other)
          return false;
        if (*first != *other) {
          connected[*first].push_back(*other);
          connected[*other].push_back(*first);
        }
      }
    }
    SmallVector<uint32_t> pending(roots.begin(), roots.end());
    DenseSet<Operation *> visited;
    auto add = [&](uint32_t root) {
      if (roots.insert(root).second)
        pending.push_back(root);
    };
    while (!pending.empty()) {
      uint32_t root = pending.pop_back_val();
      if (stores.contains(root))
        return false;
      for (uint32_t member : connected[root])
        add(member);
      for (Operation *actor : drivers[root]) {
        if (!visited.insert(actor).second)
          continue;
        if (unknown.contains(actor))
          return false;
        for (uint32_t input : inputs[actor])
          add(input);
      }
    }
    return true;
  }
};

// All rows of one event control resume the same activation (IEEE 1800-2023
// 9.4.2.1). A single argument-free site with a body and current fragments
// gives materializeDirectFragments an exact owner. Both routes then select
// that body, a direct coordinator or a periodic copy of the same store.
// Initial evaluation of continuous and combinational logic settles before
// the loop takes the calendar (4.5, 4.9.1, 9.2.2.2).
bool collectGeneratedOwners(const NativePipelineAnalysis &plan,
                            const analysis::HandleDataflowAnalysis &provenance,
                            SymbolTable &symbols,
                            DenseSet<Operation *> &generated, NetInputs *nets) {
  const auto &layout = *plan.stateLayout;
  const auto &fanout = plan.staticFanoutPlan;
  const auto &eligibility = plan.aotEligibility;
  DenseMap<uint32_t, sim::SimFuncOp> actors;
  for (auto [op, slot] : eligibility.getActorSlots())
    actors.try_emplace(slot, cast<sim::SimFuncOp>(op));
  for (const auto &row : fanout.entries) {
    auto actor = actors.lookup(row.actor_slot);
    auto frame = plan.analyses.find(actor);
    auto fragments = fanout.fragments.find({row.actor_slot, row.continuation});
    if (!actor || plan.aotActorSlotFor(actor) != row.actor_slot ||
        !row.continuation ||
        (row.reserved &
         (TALOS_RT_FANOUT_RANKED_WAIT | TALOS_RT_FANOUT_DYNAMIC_WATCH)) ||
        fragments == fanout.fragments.end() || fragments->second.empty() ||
        frame == plan.analyses.end() ||
        frame->second->getSuspensions().size() != 1 ||
        eligibility.getBytecodeFragments().contains(actor) ||
        eligibility.getRuntimeCheckpointActors().contains(actor) ||
        eligibility.getRuntimeOwnedFanoutActors().contains(actor))
      return false;
    const auto &site = frame->second->getSuspensions().front();
    if (site.continuationID != row.continuation ||
        site.continuation->getNumArguments() ||
        !isa<sim::SimSuspendEdgeOp, sim::SimSuspendChangeOp,
             sim::SimSuspendAnyOp>(site.operation))
      return false;
    if (nets)
      nets->inputs[actor].push_back(row.static_state);
    if (!generated.insert(actor).second)
      continue;
    auto ref = schedule::get<schedule::Field::EvalBody>(actor);
    auto body =
        ref ? symbols.lookup<sim::SimFuncOp>(ref.getValue()) : sim::SimFuncOp{};
    // Check the actual activation too. Fusion can implement some NBAs as
    // blocking stores. Neither those nor queued updates can reach a runtime
    // waiter, and no call or spawn can introduce other work (4.5, 10.4.2).
    if (!body || body.isExternal() ||
        analysis::isUnguardedFinishingWaiter(actor) ||
        schedule::has<schedule::Field::EvalCheckpointOnly>(body))
      return false;
    auto handles = provenance.analyze(body);
    // A dynamic index can select different lanes of one proven root
    // (7.4.5). Capture metadata alone does not prove an address.
    auto destination = [&](Value value) -> std::optional<uint32_t> {
      auto fact = handles.facts.lookup(value);
      auto proof = handles.certificates.lookup(value);
      if (fact.resource != schedule::ComputeResourceKind::Storage ||
          !fact.descriptor ||
          (!proof.constantAddress && proof.directDynamicSelection != value))
        return std::nullopt;
      return staticRoot(layout, fact.resource, *fact.descriptor);
    };
    auto check = body.walk([&](Operation *op) {
      if (isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op)) {
        // The direct display ABI reads a whole string variable in place
        // (6.16). Other managed loads can require a runtime checkpoint.
        bool string = isa<sim::StringType>(op->getResult(0).getType());
        if (!nets && !string)
          return WalkResult::advance();
        Value input = op->getOperand(0);
        auto fact = handles.facts.lookup(input);
        auto root = fact.descriptor
                        ? staticRoot(layout, fact.resource, *fact.descriptor)
                        : std::nullopt;
        bool fixed = root && handles.certificates.lookup(input).projected;
        if (string && (!fixed || !plan.directStringRoots.contains(*root)))
          return WalkResult::interrupt();
        if (nets) {
          if (fixed)
            nets->inputs[actor].push_back(*root);
          else
            nets->unknown.insert(actor);
        }
        return WalkResult::advance();
      }
      if (nets && isa<sim::SimTimeNowOp>(op))
        nets->unknown.insert(actor);
      if (auto store = dyn_cast<sim::SimRefStoreOp>(op)) {
        auto root = destination(store.getReference());
        if (!root || fanout.runtimeTransitionStates.contains(*root) ||
            !layout.directHandles.contains(*root))
          return WalkResult::interrupt();
        if (nets)
          nets->stores.insert(*root);
        return WalkResult::advance();
      }
      if (auto enqueue = dyn_cast<sim::SimNBAEnqueueOp>(op)) {
        auto root = destination(enqueue.getDestination());
        if (!root || !layout.nbaHandles.contains(*root) ||
            !enqueue.getSiteAttr() || enqueue.getDelay() ||
            enqueue.getClockingOutput())
          return WalkResult::interrupt();
        return WalkResult::advance();
      }
      // Immediate resolution can change any wire of the component
      // (6.6.1, 23.3.3.7).
      if (isa<sim::SimDriverDriveOp, sim::SimDriverDriveChangedOp>(op)) {
        auto net = handles.facts.lookup(op->getOperand(0));
        if (net.resource != schedule::ComputeResourceKind::Net ||
            !net.descriptor || net.dynamic ||
            !layout.nets.contains(*net.descriptor) ||
            schedule::has<schedule::Field::DeferNetResolution>(op) ||
            sim::has<sim::metadata::UserNetRawDrive>(op))
          return WalkResult::interrupt();
        if (nets) {
          // A context-only body cannot take a driver through an unverified
          // capture. The handle fact names the net of the physical driver.
          auto root = staticRoot(layout, net.resource, *net.descriptor);
          if (!root || body.getNumArguments() != 1 ||
              !isa<sim::ContextType>(body.getArgument(0).getType()))
            return WalkResult::interrupt();
          nets->drivers[*root].push_back(actor);
        }
        return WalkResult::advance();
      }
      // A simple assertion reports in this activation (16.3). Direct
      // displays print snapshots (21.2.1). Without VPI error callbacks,
      // $error only latches the final status (20.10). Other direct output
      // can request termination or queue a deferred report (16.4.1).
      if ((isa<sim::SimDisplayOp>(op) && analysis::isDirectOutput(op)) ||
          (isa<sim::SimErrorOp>(op) && !plan.vpi.allowsRead()))
        return WalkResult::advance();
      // $time, $stime and $realtime read the current slot (20.3.1-3).
      if (op == body || isa<sim::SimTimeNowOp, sim::SimReturnOp>(op) ||
          (!isa<CallOpInterface>(op) && isMemoryEffectFree(op)))
        return WalkResult::advance();
      return WalkResult::interrupt();
    });
    if (check.wasInterrupted())
      return false;
  }

  return true;
}

using BlockWatches =
    DenseSet<std::tuple<Block *, uint32_t, uint64_t, uint64_t>>;

// Between runtime deadlines the clock and every activation it can reach
// must leave every runtime subscription alone (IEEE 1800-2023 4.5, 9.4.1-3).
// Include the inputs of every drive that can reach a watched net. A drive
// can itself need a checkpoint to publish its result. If its inputs change
// only at startup or at a deadline, the scheduler owns that slot (4.5).
bool collectTimedWatches(const NativePipelineAnalysis &plan,
                         const analysis::HandleDataflowAnalysis &provenance,
                         SymbolTable &symbols, DenseSet<Operation *> &generated,
                         BlockWatches &watches) {
  using Kind = schedule::ComputeEffectKind;
  using Resource = schedule::ComputeResourceKind;
  using Target = schedule::ComputeTargetKind;
  using Entry = sim::EntryKind;
  auto design = plan.metadataDesign;
  const auto &layout = *plan.stateLayout;
  const auto &fanout = plan.staticFanoutPlan;
  const auto &roots = fanout.runtimeTransitionStates;
  const auto &slots = plan.aotEligibility.getActorSlots();
  if (layout.hasPassSwitch || plan.hasLanguageOverride ||
      plan.vpi.allowsWrite() || !fanout.clockingEventStates.empty() ||
      plan.transitionObservers || !plan.runtimeCheckpointContinuations.empty())
    return false;
  for (uint32_t root : roots)
    if (!fanout.runtimeWatches.count(root))
      return false;

  NetInputs nets;
  bool watchesNet = llvm::any_of(layout.netLayouts, [&](const auto &net) {
    return roots.contains(net.handleID);
  });
  if (!collectGeneratedOwners(plan, provenance, symbols, generated,
                              watchesNet ? &nets : nullptr))
    return false;
  DenseSet<uint32_t> required(roots);
  if (watchesNet && !nets.collect(layout, required))
    return false;
  DenseSet<uint32_t> clocks;
  for (auto clock : plan.periodicClocks) {
    if (required.contains(clock.getStaticState()))
      return false;
    clocks.insert(clock.getActorSlot());
  }
  for (uint32_t root : required)
    if (layout.nbaHandles.contains(root))
      return false;

  // Graph effects include callees and fused activations. The same storage
  // root covers every selection. No runtime NBA may share a generated queue
  // (IEEE 1800-2023 4.6(b), 10.4.2).
  DenseSet<uint32_t> written;
  analysis::ComputeGraphBlockIndex blocks;
  for (Attribute node : design.getComputeGraphAttr().getNodes()) {
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(node);
    if (!fragment)
      continue;
    auto actor =
        symbols.lookup<sim::SimFuncOp>(fragment.getFunction().getValue());
    if (!actor)
      return false;
    for (auto effect :
         fragment.getEffects().getAsRange<schedule::ComputeEffectAttr>()) {
      if (effect.getEffect() == Kind::Read)
        continue;
      // A generated body leaves the loop before it triggers an event, and the
      // runtime runs that activation and the rest of its time step.
      if (effect.getEffect() == Kind::Trigger)
        continue;
      if (effect.getEffect() == Kind::Watch &&
          effect.getResource() == Resource::Object &&
          !generated.contains(actor))
        continue;
      if (effect.getTarget() != Target::Descriptor || effect.getDeferred() ||
          effect.getTrigger() == schedule::ComputeTriggerKind::Event)
        return false;
      auto root =
          staticRoot(layout, effect.getResource(), effect.getDescriptor());
      if (!root)
        return false;
      if (effect.getResource() == Resource::Net &&
          effect.getEffect() == Kind::Drive) {
        if (!required.contains(*root))
          continue;
        // A constant continuous assignment or port initializer has only
        // its time-zero evaluation (4.9.1, 4.9.6).
        auto kind = actor.getEntryKind();
        bool startup =
            (kind == Entry::Continuous || kind == Entry::PortInitialize ||
             kind == Entry::RootInitializer) &&
            llvm::hasSingleElement(actor.getBody()) &&
            isa<sim::SimReturnOp>(actor.getBody().front().getTerminator());
        if (effect.getDynamic() || (!generated.contains(actor) && !startup))
          return false;
        written.insert(*root);
        continue;
      }
      if (effect.getEffect() == Kind::Watch) {
        if (!generated.contains(actor)) {
          if (slots.contains(actor) || !roots.contains(*root) ||
              effect.getDynamic() || !effect.getWidth())
            return false;
          watches.insert({blocks.lookup(actor, fragment.getBlock()), *root,
                          effect.getLow(), effect.getWidth()});
        }
        continue;
      }
      if (effect.getResource() != Resource::Storage)
        return false;
      if (effect.getEffect() == Kind::NBA) {
        if (!generated.contains(actor) || !layout.nbaHandles.contains(*root))
          return false;
        continue;
      }
      if (effect.getEffect() != Kind::Write)
        return false;
      if (!required.contains(*root))
        continue;
      auto slot = plan.aotActorSlotFor(actor);
      if (actor.getEntryKind() != Entry::RootInitializer &&
          (actor.getEntryKind() != Entry::Initial ||
           (slot && clocks.contains(*slot)) ||
           schedule::has<schedule::Field::EvalBody>(actor) ||
           llvm::any_of(actor.getBody(), [](Block &block) {
             auto *op = block.getTerminator();
             return sim::isTypedSuspensionOp(op) &&
                    !isa<sim::SimSuspendDelayOp>(op);
           })))
        return false;
      written.insert(*root);
    }
  }
  return written.size() == required.size();
}

// A delay or a join of timed children needs the runtime only at a deadline
// (IEEE 1800-2023 4.5, 9.3.2, 9.4.1). Check every body, including tasks and
// fork children, and every suspension, including those after the delay.
// Named events and object waits need not have a static transition root, and
// an actor with a fanout row but no eval body can still run in the runtime.
bool hasRuntimeEventWait(const NativePipelineAnalysis &plan,
                         const analysis::HandleDataflowAnalysis &provenance,
                         SymbolTableCollection &tables) {
  auto design = plan.metadataDesign;
  const auto &eligibility = plan.aotEligibility;
  const bool hasRoots = !plan.staticFanoutPlan.runtimeTransitionStates.empty();
  DenseSet<Operation *> generated;
  BlockWatches watches;
  if (hasRoots &&
      !collectTimedWatches(plan, provenance, tables.getSymbolTable(design),
                           generated, watches))
    return true;

  // The design is immutable throughout this proof. A parent may supply
  // many captures, and one function may contain many waits.
  DenseMap<Operation *, std::unique_ptr<analysis::HandleDataflowResult>> cache;
  auto handlesFor = [&](sim::SimFuncOp actor) -> const auto & {
    auto &result = cache[actor];
    if (!result)
      result = std::make_unique<analysis::HandleDataflowResult>(
          provenance.analyze(actor));
    return *result;
  };
  std::optional<analysis::SymbolUsers> users;
  // Every spawn must supply the physical range named by a fork child's
  // capture metadata (IEEE 1800-2023 9.3.2, 9.4.2).
  auto fixedCapture = [&](sim::SimFuncOp actor, Value value,
                          const analysis::HandleFact &fact) {
    auto arg = dyn_cast<BlockArgument>(value);
    if (!arg || arg.getOwner() != &actor.getBody().front() ||
        !actor.isPrivate() || actor.getEntryKind() != sim::EntryKind::Fork)
      return false;
    if (!users && failed(users.emplace().build(tables, design)))
      return false;
    auto uses = users->getUsers(actor);
    if (uses.empty())
      return false;
    for (Operation *use : uses) {
      auto spawn = dyn_cast<sim::SimSpawnOp>(use);
      if (!spawn || spawn.getCallee() != actor.getSymName())
        return false;
      Value actual = spawn.getOperand(arg.getArgNumber());
      const auto &caller = handlesFor(spawn->getParentOfType<sim::SimFuncOp>());
      if (!caller.certificates.lookup(actual).projected ||
          !(caller.facts.lookup(actual) == fact))
        return false;
    }
    return true;
  };
  auto result = design.walk([&](Operation *op) {
    // Wire and tri have identical resolution (IEEE 1800-2023 6.6.1).
    if (auto net = dyn_cast<sim::SimNetDeclOp>(op);
        hasRoots && net &&
        (net.getNettypeAttr() || net.getPropagationDelaysAttr() ||
         (net.getResolutionKind() != sim::NetResolutionKind::Wire &&
          net.getResolutionKind() != sim::NetResolutionKind::Tri)))
      return WalkResult::interrupt();
    if (hasRoots &&
        (isa<sim::SimProcessControlOp, sim::SimDisableChildrenOp,
             sim::SimControlDisableOp, sim::SimControlDisableSelectedOp,
             sim::SimNetAttachDelayEvaluatorOp>(op) ||
         analysis::mayRunForeignDesignCode(op)))
      return WalkResult::interrupt();
    if (auto watch = dyn_cast<sim::SimManagedWatchOp>(op);
        hasRoots && watch &&
        watch.getKind() != sim::ManagedWatchKind::Event)
      return WalkResult::interrupt();
    if (isa<sim::SimEventSnapshotRegisterOp>(op))
      return WalkResult::interrupt();
    if (!sim::isTypedSuspensionOp(op) ||
        isa<sim::SimSuspendDelayOp, sim::SimSuspendJoinOp,
            sim::SimSuspendChildrenOp, sim::SimSuspendForeverOp>(op))
      return WalkResult::advance();
    auto actor = op->getParentOfType<sim::SimFuncOp>();
    if (!actor || actor.getHomeRegion() != sim::EventRegion::Active ||
        !isa<sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp,
             sim::SimSuspendAnyOp>(op) ||
        !analysis::resumesInEvalRegion(op))
      return WalkResult::interrupt();
    if (eligibility.getActorSlots().contains(actor)) {
      bool direct = hasRoots ? generated.contains(actor)
                             : schedule::has<schedule::Field::EvalBody>(actor);
      return direct ? WalkResult::advance() : WalkResult::interrupt();
    }

    // Each operand needs a fixed Watch at this site, also in a function's
    // fork child (IEEE 1800-2023 9.4.2-3, 13.4.4). An event-triggered watch
    // (10.3, 15.5.3) wakes only when the runtime triggers a named event.
    auto region = op->getAttrOfType<sim::EventRegionAttr>("resume_region");
    if (region && region.getValue() != sim::EventRegion::Active)
      return WalkResult::interrupt();
    const auto &handles = handlesFor(actor);
    auto any = dyn_cast<sim::SimSuspendAnyOp>(op);
    auto operands =
        op->getOperands().take_front(any ? any.getWatched().size() : 1);
    for (Value value : operands) {
      if (auto watch = value.getDefiningOp<sim::SimManagedWatchOp>();
          watch && watch.getKind() == sim::ManagedWatchKind::Event)
        continue;
      if (!hasRoots)
        return WalkResult::interrupt();
      auto fact = handles.facts.lookup(value);
      if (!fact.descriptor || fact.dynamic)
        return WalkResult::interrupt();
      auto root =
          staticRoot(*plan.stateLayout, fact.resource, *fact.descriptor);
      if (!root ||
          (!handles.certificates.lookup(value).projected &&
           !fixedCapture(actor, value, fact)) ||
          !watches.contains({op->getBlock(), *root, fact.low,
                             fact.width ? fact.width : fact.rootWidth}))
        return WalkResult::interrupt();
    }
    return WalkResult::advance();
  });
  return result.wasInterrupted();
}

/// The bootstrap class of every suspension of `actor` that resumes at
/// `continuation`. Several suspensions, of any kind, may share a site: all
/// must belong to the prefix, and one once-reached wait makes the site Once.
InitialBootstrap classifyInitialBootstrapSite(sim::SimFuncOp actor,
                                              uint32_t continuation) {
  bool matched = false;
  InitialBootstrap result = InitialBootstrap::Loop;
  actor.walk([&](Operation *operation) {
    if (!operation->hasTrait<OpTrait::IsTerminator>())
      return;
    auto site =
        operation->getAttrOfType<schedule::ContinuationSiteAttr>("site");
    if (!site || site.getId() != continuation)
      return;
    matched = true;
    InitialBootstrap wait = classifyInitialBootstrapWait(operation);
    if (wait == InitialBootstrap::None || result == InitialBootstrap::None)
      result = InitialBootstrap::None;
    else if (wait == InitialBootstrap::Once)
      result = InitialBootstrap::Once;
  });
  return matched ? result : InitialBootstrap::None;
}

/// Whether a static fanout entry watches a periodic clock bit or a periodic
/// alias target. talos_rt_v2_scheduler_prepare_periodic_aot drains exactly
/// those runtime waiters, edge by edge, before the generated loop owns the
/// calendar.
bool watchesPeriodicSource(const NativeStateLayout &layout,
                           ArrayRef<NativePeriodicClock> clocks,
                           ArrayRef<NativePeriodicAlias> aliases,
                           const talos_rt_static_fanout_entry &entry) {
  // Exactly the source bit: a wider entry also watches bits that only the
  // generated closure writes, and an edge on a vector watches its least
  // significant bit (9.4.2), not necessarily the periodic one.
  auto covers = [&](uint32_t staticState, uint64_t bitOffset) {
    if (entry.static_state != staticState || entry.bit_width != 1)
      return false;
    const auto *bound = layout.findBound(staticState);
    if (!bound || bitOffset < bound->offset ||
        bitOffset - bound->offset >= bound->width)
      return false;
    return entry.low_bit == bitOffset - bound->offset;
  };
  return llvm::any_of(clocks,
                      [&](const NativePeriodicClock &clock) {
                        return covers(clock.getStaticState(),
                                      clock.getBitOffset());
                      }) ||
         llvm::any_of(aliases, [&](const NativePeriodicAlias &alias) {
           return covers(alias.getTargetStaticState(),
                         alias.getTargetBitOffset());
         });
}

// Only follow a combinational transfer with one scalar output. A register
// samples its data on the clock, and a process with multiple outputs may
// also write unrelated data. Neither proves a derived clock. More complex
// cones retain the ordinary runtime subscription check at handoff. The
// runtime runs each drive of a net in `checkpointedNets` and wakes the waiter
// in either loop, so such a net does not need the shared one.
bool drivesWatchedEdge(const NativeStateLayout &layout,
                       const NativeStaticFanoutPlan &fanout,
                       const DenseSet<uint64_t> &checkpointedNets,
                       sim::SimFuncOp actor) {
  using Kind = schedule::ComputeEffectKind;
  using Resource = schedule::ComputeResourceKind;
  if (actor.getEntryKind() != sim::EntryKind::Continuous &&
      actor.getEntryKind() != sim::EntryKind::AlwaysComb)
    return false;
  ArrayAttr effects = actor.getEffectSummaryAttr();
  if (!effects)
    return false;
  schedule::ComputeEffectAttr output;
  for (auto effect : effects.getAsRange<schedule::ComputeEffectAttr>()) {
    if (effect.getEffect() != Kind::Write && effect.getEffect() != Kind::Drive)
      continue;
    if (output ||
        effect.getTarget() != schedule::ComputeTargetKind::Descriptor ||
        (effect.getResource() != Resource::Storage &&
         effect.getResource() != Resource::Net) ||
        effect.getDynamic() || effect.getDeferred() || effect.getWidth() != 1)
      return false;
    output = effect;
  }
  if (!output || (output.getResource() == Resource::Net &&
                  checkpointedNets.contains(output.getDescriptor())))
    return false;
  const auto &handles =
      output.getResource() == Resource::Net ? layout.nets : layout.storage;
  talos_rt_stable_handle_v1 decoded{};
  if (!talos_rt_stable_handle_decode(handles.lookup(output.getDescriptor()),
                                     &decoded) ||
      decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC || decoded.offset)
    return false;
  auto it = fanout.runtimeWatches.find(decoded.id);
  return it != fanout.runtimeWatches.end() &&
         llvm::any_of(it->second, [&](auto range) {
           return range.isEdge() && range.low == output.getLow();
         });
}

/// Lists the waits that the runtime serves: those of processes outside of the
/// plan, and of plan-owned processes at a wait without a generated owner. A
/// range that the runtime only reads when another event happens is not one.
/// Ranges join only with others for the same event: a change keeps the bits
/// that changed and changed back, and an edge the order (IEEE 1800-2023 9.4.2).
void collectWatchedRanges(NativeStaticFanoutPlan &fanout,
                          ArrayRef<NativeEvalFanoutOwner> owners) {
  auto &ranges = fanout.watchedRanges;
  ranges.clear();
  auto add = [&](uint32_t state, uint32_t event, uint64_t low, uint64_t width) {
    if (event != TALOS_RT_WAIT_EDGE_NONE &&
        fanout.runtimeTransitionStates.contains(state))
      ranges.push_back({state, event, low, width});
  };
  for (const auto &[state, watches] : fanout.runtimeWatches)
    for (const NativeStaticFanoutPlan::Watch &watch : watches)
      add(state, watch.event, watch.low, watch.width);
  for (auto [entry, owner] : llvm::zip(fanout.entries, owners))
    if (owner.kind == NativeEvalFanoutOwnerKind::Runtime)
      add(entry.static_state, entry.edge, entry.low_bit, entry.bit_width);
  llvm::sort(ranges, [](const auto &lhs, const auto &rhs) {
    return std::tie(lhs.static_state, lhs.edge, lhs.low_bit, lhs.bit_width) <
           std::tie(rhs.static_state, rhs.edge, rhs.low_bit, rhs.bit_width);
  });
  size_t count = 0;
  for (const talos_rt_watched_range &range : ranges) {
    if (count) {
      talos_rt_watched_range &last = ranges[count - 1];
      if (last.static_state == range.static_state && last.edge == range.edge &&
          range.low_bit <= last.low_bit + last.bit_width) {
        last.bit_width = std::max(last.low_bit + last.bit_width,
                                  range.low_bit + range.bit_width) -
                         last.low_bit;
        continue;
      }
    }
    ranges[count++] = range;
  }
  ranges.truncate(count);
}

/// The place of an exported subroutine of the design, if there is one.
std::optional<Location> findExportLocation(ModuleOp module) {
  std::optional<Location> location;
  sim::forEachDesignOp(module, [&](sim::SimFuncOp function) {
    if (!location && dpi::has<dpi::Export>(function))
      location = function.getLoc();
  });
  return location;
}

/// Constant parameter queries cannot reach design state through an export
/// (IEEE 1800-2023 35.5.1.3, 35.5.3). Keep the ordinary context/scope and VPI
/// instrumentation: this proves only that the export body needs no publication
/// of generated state. In particular, even an otherwise pure call is rejected
/// rather than relying on an incomplete interprocedural effect summary.
bool hasOnlyConstantDPIQueryExports(ModuleOp module) {
  bool found = false, valid = true;
  sim::forEachDesignOp(module, [&](sim::SimFuncOp function) {
    if (!dpi::has<dpi::Export>(function))
      return;
    found = true;
    // Export lowering moves the registration to a capture-free bridge. Admit
    // only its exact forwarding shape; prove the actual body below rather
    // than treating a call (or a bridge marker alone) as transparent.
    if (dpi::has<dpi::ExportBridge>(function)) {
      auto bodyName = dpi::get<dpi::ExportBodySymbol>(function);
      if (!bodyName || !function.getBody().hasOneBlock() ||
          function.getBody().front().getOperations().size() != 2) {
        valid = false;
        return;
      }
      Block &entry = function.getBody().front();
      auto call = dyn_cast<sim::SimCallOp>(entry.front());
      auto returned = dyn_cast<sim::SimReturnOp>(entry.back());
      if (!call || !returned || call.getCallee() != bodyName.getValue() ||
          !llvm::equal(call.getOperands(), entry.getArguments()) ||
          !llvm::equal(returned.getOperands(), call.getResults())) {
        valid = false;
        return;
      }
      function = SymbolTable::lookupNearestSymbolFrom<sim::SimFuncOp>(
          function, FlatSymbolRefAttr::get(bodyName));
      if (!function || !dpi::has<dpi::ExportBody>(function)) {
        valid = false;
        return;
      }
    }
    if (function.isExternal() ||
        function.getEntryKind() != sim::EntryKind::Function ||
        !llvm::all_of(
            function.getBody().front().getArguments(),
            [](BlockArgument argument) { return argument.use_empty(); })) {
      valid = false;
      return;
    }
    function.walk([&](Operation *operation) {
      if (operation == function.getOperation())
        return;
      valid &=
          operation->getNumRegions() == 0 && !isa<CallOpInterface>(operation) &&
          !analysis::mayRunForeignDesignCode(operation) &&
          isMemoryEffectFree(operation) &&
          llvm::all_of(operation->getOperandTypes(),
                       analysis::isPlainValueType) &&
          llvm::all_of(operation->getResultTypes(), analysis::isPlainValueType);
    });
  });
  return found && valid;
}

// A force hides all drivers of a net until release (IEEE 1800-2023
// 10.6.2). Keep each target, its aliases and collapsed ports (10.11,
// 23.3.3.7) and every contribution to that group on the runtime path.
// A continuous assignment from a variable is a separate driver (4.9.1).
bool collectOverriddenNets(sim::SimDesignOp design,
                           const NativeStateLayout &layout,
                           ArrayRef<Operation *> overrides,
                           DenseSet<uint64_t> &nets) {
  using Resource = schedule::ComputeResourceKind;
  analysis::HandleDataflowAnalysis provenance(design);
  DenseMap<Operation *, std::unique_ptr<analysis::HandleDataflowResult>> cache;
  auto handlesFor = [&](sim::SimFuncOp function) -> const auto & {
    auto [it, inserted] = cache.try_emplace(function);
    if (inserted)
      it->second = std::make_unique<analysis::HandleDataflowResult>(
          provenance.analyze(function));
    return *it->second;
  };

  SmallVector<std::pair<sim::SimFuncOp, uint64_t>> captures;
  for (Operation *op : overrides) {
    auto function = op->getParentOfType<sim::SimFuncOp>();
    if (!function)
      return false;
    Value target = op->getOperand(0);
    const auto &handles = handlesFor(function);
    auto fact = handles.facts.lookup(target);
    if (fact.dynamic || !fact.descriptor ||
        !staticRoot(layout, fact.resource, *fact.descriptor))
      return false;
    if (fact.resource == Resource::Net) {
      nets.insert(*fact.descriptor);
      if (!handles.certificates.lookup(target).projected)
        captures.emplace_back(function, *fact.descriptor);
    }
  }

  // A capture descriptor alone does not prove its binding. Check every
  // source of this root through subroutine calls and forked processes
  // (IEEE 1800-2023 13.5, 9.3.2).
  analysis::SymbolUsers users;
  SymbolTableCollection tables;
  if (!captures.empty() && failed(users.build(tables, design)))
    return false;
  DenseSet<std::pair<Operation *, uint64_t>> visited;
  while (!captures.empty()) {
    auto [function, net] = captures.pop_back_val();
    if (!visited.insert({function, net}).second)
      continue;
    auto sites = users.getUsers(function);
    if (!function.isPrivate() || sites.empty())
      return false;
    const auto &handles = handlesFor(function);
    for (BlockArgument arg : function.getArguments()) {
      if (!isa<sim::NetType>(arg.getType()) ||
          handles.facts.lookup(arg).descriptor != net)
        continue;
      for (Operation *site : sites) {
        auto caller = site->getParentOfType<sim::SimFuncOp>();
        StringRef callee =
            llvm::TypeSwitch<Operation *, StringRef>(site)
                .Case<sim::SimCallOp, sim::SimSpawnOp, sim::SimTaskCallOp>(
                    [](auto call) { return call.getCallee(); })
                .Default(StringRef{});
        if (!caller || callee != function.getSymName())
          return false;
        Value actual = site->getOperand(arg.getArgNumber());
        const auto &source = handlesFor(caller);
        auto fact = source.facts.lookup(actual);
        if (fact.dynamic || fact.descriptor != net)
          return false;
        if (!source.certificates.lookup(actual).projected)
          captures.emplace_back(caller, net);
      }
    }
  }

  if (nets.empty())
    return true;

  // Handle permissions cover whole descriptors, including connections
  // between different slices of an intermediate vector.
  llvm::EquivalenceClasses<uint64_t> groups;
  for (auto connection : design.getOps<sim::SimNetConnectDeclOp>())
    groups.unionSets(connection.getLhsNetId(), connection.getRhsNetId());
  for (const auto *group : groups) {
    auto members = groups.members(*group);
    if (llvm::any_of(members, [&](uint64_t id) { return nets.contains(id); }))
      nets.insert(members.begin(), members.end());
  }
  return true;
}

// A Pure operation can still call the runtime. A service is eligible only
// with the same permission used by the lowered call verifier (4.6).
static bool isInlineEvalOperation(Operation *op) {
  if (isa_and_nonnull<runtime::TalosRuntimeDialect>(op->getDialect())) {
    auto call = runtime::getRuntimeCall(op);
    return call && isEvalInline(runtime::getRuntimeEntry(*call));
  }
  using Entry = NativeRuntimeEntry;
  static const DenseMap<TypeID, bool> allowed = {
#define TALOS_EVAL_VALUE(Op) {TypeID::get<sim::Op>(), true},
#define TALOS_EVAL_SERVICE(Op, Name)                                           \
  {TypeID::get<sim::Op>(), isEvalInline(Entry::Name)},
#define TALOS_EVAL_SERVICES(Op, First, Second)                                 \
  {TypeID::get<sim::Op>(),                                                     \
   isEvalInline(Entry::First) && isEvalInline(Entry::Second)},
#include "NativeEvalOps.def"
#undef TALOS_EVAL_SERVICES
#undef TALOS_EVAL_SERVICE
#undef TALOS_EVAL_VALUE
  };
  return allowed.lookup(op->getName().getTypeID());
}

// Only the private activation can be cut. A path probe dry-runs this CFG
// before either generated copy executes (IEEE 1800-2023 4.6). At a cut it
// returns the checkpoint answer and the scheduler executes the intact
// source actor once, with its own process token and NBA order (10.4.2).
// Returns the blocks to cut, or nothing if the activation has to stay whole.
static DenseSet<Block *> findProcessCuts(sim::SimFuncOp actor,
                                         sim::SimFuncOp body,
                                         ArrayRef<Operation *> blockers,
                                         bool guardIdle) {
  auto owners = schedule::get<schedule::Field::EvalSourceOwners>(body);
  auto owner = owners && owners.size() == 1
                   ? dyn_cast<schedule::SourceOwnerAttr>(owners[0])
                   : schedule::SourceOwnerAttr{};
  // A handoff or lowered clocked control can advance its program
  // counter between waits. Only restart a single source continuation.
  if (!owner || !body.isPrivate() ||
      owner.getCodeUnit() != actor.getCodeUnitIdAttr() ||
      owner.getContinuation() !=
          schedule::get<schedule::Field::EvalContinuation>(body) ||
      !schedule::has<schedule::Field::EvalRawCaptures>(body) ||
      schedule::has<schedule::Field::EvalHandoffBodies>(actor) ||
      schedule::has<schedule::Field::ClockedControl>(actor) ||
      body.getFunctionType().getNumResults() ||
      body.getEntryKind() != sim::EntryKind::Function)
    return {};

  // A nested operation may be conditional within its containing block.
  // Stop at the outer operation, before evaluating any of its regions.
  Region &region = body.getBody();
  DenseSet<Block *> cuts;
  for (Operation *op : blockers) {
    Operation *outer = region.findAncestorOpInRegion(*op);
    if (!outer)
      return {};
    cuts.insert(outer->getBlock());
  }
  DenseSet<Block *> reachable;
  SmallVector<Block *> pending{&region.front()};
  bool direct = false;
  bool work = false;
  while (!pending.empty()) {
    Block *block = pending.pop_back_val();
    if (!reachable.insert(block).second || cuts.contains(block))
      continue;
    direct |= isa<sim::SimReturnOp>(block->getTerminator());
    if (guardIdle && !work)
      work = llvm::any_of(block->without_terminator(), [](Operation &op) {
        return !isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op) &&
               !isMemoryEffectFree(&op);
      });
    llvm::append_range(pending, block->getSuccessors());
  }
  // The checkpoint wrapper already skips an idle edge on a shared
  // calendar. An initial procedure also has a return for a wait that
  // is no longer armed (9.2.1). Keep the wrapper's guard when these
  // paths are the only alternatives to a process checkpoint.
  if (!direct || (guardIdle && !work))
    return {};
  return cuts;
}

static void cutProcessPaths(sim::SimFuncOp body,
                            const DenseSet<Block *> &cuts) {
  Region &region = body.getBody();
  // Leave all SSA uses intact until the complete unreachable subgraph
  // can be erased, including loop-carried uses in successor blocks.
  IRRewriter builder(body.getContext());
  for (Block &block : llvm::make_early_inc_range(region)) {
    if (!cuts.contains(&block))
      continue;
    Location loc = block.front().getLoc();
    block.splitBlock(block.begin());
    builder.setInsertionPointToEnd(&block);
    // This existing status boundary is intercepted at block entry by
    // both probes. Reaching it in either direct copy is an invalid route.
    Value bits =
        arith::ConstantIntOp::create(builder, loc, TALOS_RT_INVALID_ROUTE, 32);
    Value status = runtime::RTStatusFromBitsOp::create(
        builder, loc, runtime::StatusType::get(body.getContext()), bits);
    sim::SimStatusCheckOp::create(builder, loc, status);
    sim::SimReturnOp::create(builder, loc, ValueRange{});
  }
  (void)eraseUnreachableBlocks(builder, region, /*recurse=*/false);
  discardable::mark<schedule::ProcessCheckpoint>(body);
}

// Active processes can run in either order (IEEE 1800-2023 4.7). A net
// access that runs at a checkpoint can be dispatched directly on the clock
// edge. Moving output off that path can let a concurrent $finish (20.2)
// run first. Preserve the checkpoint for peers on the same static edge.
DenseSet<uint32_t> competingOutputSlots(const NativePipelineAnalysis &plan) {
  DenseSet<uint32_t> outputs, finishes, peers;
  auto design = plan.metadataDesign;
  design.walk([&](Operation *op) {
    if (!isa<sim::SimDisplayOp, sim::SimFinishOp>(op))
      return;
    if (auto slot = plan.aotActorSlotFor(op->getParentOfType<sim::SimFuncOp>()))
      (isa<sim::SimFinishOp>(op) ? finishes : outputs).insert(*slot);
  });
  if (outputs.empty() || finishes.empty())
    return peers;

  auto key = [](const talos_rt_static_fanout_entry &row) {
    return std::tuple{row.static_state, row.low_bit, row.edge};
  };
  // Two distinct slots suffice: at least one differs from any given slot.
  struct Edge {
    SmallVector<uint32_t, 2> outputs, finishes;
  };
  DenseMap<std::tuple<uint32_t, uint64_t, uint32_t>, Edge> edges;
  for (const auto &row : plan.staticFanoutPlan.entries) {
    if (row.edge != TALOS_RT_WAIT_EDGE_POSEDGE &&
        row.edge != TALOS_RT_WAIT_EDGE_NEGEDGE)
      continue;
    auto record = [&](auto &slots) {
      if (slots.size() < 2 && !llvm::is_contained(slots, row.actor_slot))
        slots.push_back(row.actor_slot);
    };
    if (outputs.contains(row.actor_slot))
      record(edges[key(row)].outputs);
    if (finishes.contains(row.actor_slot))
      record(edges[key(row)].finishes);
  }
  for (const auto &row : plan.staticFanoutPlan.entries) {
    auto found = edges.find(key(row));
    if (found == edges.end())
      continue;
    auto hasPeer = [&](ArrayRef<uint32_t> slots) {
      return slots.size() == 2 ||
             (!slots.empty() && slots.front() != row.actor_slot);
    };
    if ((outputs.contains(row.actor_slot) && hasPeer(found->second.finishes)) ||
        (finishes.contains(row.actor_slot) && hasPeer(found->second.outputs)))
      peers.insert(row.actor_slot);
  }
  return peers;
}
} // namespace

LogicalResult NativePipelineAnalysis::planState() {
  if (bytecodeOnly)
    return success();
  vpi = analysis::SimulationVPIAnalysis::compute(metadataDesign);
  stateLayout->retainContinuousHistory =
      analysis::needsContinuousContributionHistory(metadataDesign);
  SmallVector<Operation *> overrides;
  bool hasPowerUpdates = false;
  module.walk([&](Operation *operation) {
    hasPowerUpdates |=
        isa<sim::SimPowerNBAOp, sim::SimPowerNBAViewOp>(operation);
    if (isa<sim::SimOverrideOp, sim::SimReleaseOverrideOp>(operation))
      overrides.push_back(operation);
    hasDynamicLanguageOverride |= isa<sim::SimDynamicOverrideOp>(operation);
    if (auto function = dyn_cast<sim::SimFuncOp>(operation))
      hasLanguageObserver |=
          function.getEntryKind() == sim::EntryKind::Observer;
    hasPostponedObservers |=
        isa<sim::SimDumpOpenOp, sim::SimDumpOpenStringOp,
            sim::SimDumpTimescaleOp, sim::SimDumpVarsOp, sim::SimDumpAllOp,
            sim::SimDumpControlOp, sim::SimDumpLimitOp, sim::SimDumpFlushOp,
            sim::SimDumpPortsOp, sim::SimDumpPortsControlOp,
            sim::SimMonitorRegisterOp>(operation);
  });
  hasLanguageOverride = hasDynamicLanguageOverride || !overrides.empty();
  // A dump file is opened (IEEE 1800-2023 21.7, 21.7.3) and a $monitor started
  // (21.2.3) only by these tasks, so a generated periodic loop needs
  // end-of-slot postponed hooks only in a design that contains one.
  // --debug-check-wakeups looks at every waiter there. The checked loop thus
  // differs from the normal one: it ends each slot in the runtime and takes
  // the edges that wake nobody one by one.
  if (hasPostponedObservers || native::has<native::CheckWakeups>(module) ||
      (vpi.requiresPublicationGuards() && !vpi.allowsWrite()))
    ::talos::schedule::set<::talos::schedule::Field::EvalPostponedObservers>(
        module, UnitAttr::get(module.getContext()));
  if (!hasLanguageOverride && !hasPowerUpdates && vpi.hasComputeGraph() &&
      vpi.getMode() == schedule::ComputeVPIMode::Off &&
      native::has<native::ClosedExecutable>(module) &&
      native::has<native::TwoState>(module) &&
      !sim::has<sim::metadata::SnapshotPublications>(module)) {
    analysis::DPIEffectAnalysis dpi(metadataDesign);
    bool unreachable = runtime::bitEnumContainsAny(
        runtime::getExecutionFlags(module),
        runtime::ExecutionFlags::UnreachableDPIExports);
    stateLayout->closedTwoStateFrameStores =
        !dpi.anyCallMayAccessDesign() &&
        (unreachable || dpi.exportsAreTransparent());
  }
  stateLayout->directActivationReads =
      !vpi.allowsWrite() && vpi.requiresPublicationGuards() &&
      !hasLanguageOverride &&
      !sim::has<sim::metadata::SnapshotPublications>(module);
  stateLayout->directSubscriberReads =
      stateLayout->directActivationReads && !hasLanguageObserver;
  DenseSet<uint64_t> overriddenNets;
  bool guarded = vpi.requiresPublicationGuards();
  bool allowNets = !guarded || !hasLanguageObserver;
  if (hasLanguageOverride)
    allowNets = !guarded && !hasPowerUpdates && !stateLayout->hasPassSwitch &&
                !hasDynamicLanguageOverride && metadataDesign &&
                collectOverriddenNets(metadataDesign, *stateLayout, overrides,
                                      overriddenNets);
  if (allowNets) {
    auto &handles =
        guarded ? stateLayout->guardedHandles : stateLayout->directHandles;
    for (const auto &net : stateLayout->netLayouts)
      if (!overriddenNets.contains(net.id))
        handles.insert(net.handleID);
    if (!guarded)
      for (const auto &driver : stateLayout->driverLayouts)
        if (!overriddenNets.contains(driver.netId))
          handles.insert(driver.handleID);
  }
  if (staticSuperstep &&
      (!metadataDesign || staticSuperstep.getSourceGraph() !=
                              metadataDesign.getComputeGraphAttr()))
    return module.emitError(
        "native lowering rejected stale static-superstep metadata");
  if (metadataDesign) {
    FailureOr<analysis::StaticSpecializationAnalysis> analyzed =
        analysis::StaticSpecializationAnalysis::compute(metadataDesign);
    if (failed(analyzed))
      return failure();
    staticSpecialization = analyzed->getPlan();
    llvm::append_range(staticNBACommits, analyzed->getOrderedNBACommits());
    DenseSet<uint64_t> plannedNBARoots;
    for (const auto &[descriptor, root] : analyzed->getRoots()) {
      if (!root.getDirect() && !root.getGuarded() && !root.getNba())
        continue;
      if (root.getWidth() == 0)
        return module.emitError(
            "native lowering rejected invalid static-specialization root");
      auto handle = stateLayout->storage.find(descriptor);
      if (handle == stateLayout->storage.end())
        return module.emitError(
            "static-specialization root references unknown storage");
      talos_rt_stable_handle_v1 decoded{};
      if (!talos_rt_stable_handle_decode(handle->second, &decoded) ||
          decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC || decoded.offset != 0)
        return module.emitError(
            "static-specialization root has an invalid native handle");
      const auto *bound = stateLayout->findBound(decoded.id);
      if (!bound || bound->width != root.getWidth())
        return module.emitError(
            "static-specialization root disagrees with native state layout");
      if (root.getDirect())
        stateLayout->directHandles.insert(decoded.id);
      if (root.getGuarded())
        stateLayout->guardedHandles.insert(decoded.id);
      if (root.getNba()) {
        plannedNBARoots.insert(descriptor);
        stateLayout->nbaHandles.insert(decoded.id);
      }
    }
    if (analyzed->getNBARoots().size() != plannedNBARoots.size())
      return module.emitError(
          "static-specialization NBA root policies disagree with the "
          "ordered inventory");
    // IEEE 1800-2023 6.16: a whole string variable holds one value word, a
    // slot of the state planes that the collector scans as a root. Without
    // VPI publication guards or procedural overrides, generated code may read
    // and write that word in place, as it does a fixed packed root; a
    // generated eval body's access certifies it as direct (planSchedule).
    if (!hasLanguageOverride && !vpi.requiresPublicationGuards())
      for (auto storage :
           metadataDesign.getBody().front().getOps<sim::SimStorageDeclOp>()) {
        if (!isa<sim::StringType>(storage.getType()))
          continue;
        auto handle = stateLayout->storage.find(storage.getId());
        talos_rt_stable_handle_v1 decoded{};
        if (handle == stateLayout->storage.end() ||
            !talos_rt_stable_handle_decode(handle->second, &decoded) ||
            decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC ||
            decoded.offset != 0)
          continue;
        const auto *bound = stateLayout->findBound(decoded.id);
        if (bound && bound->width == 64)
          directStringRoots.insert(decoded.id);
      }
  }
  if (auto mode =
          ::talos::schedule::get<::talos::schedule::Field::NativeScheduler>(
              module))
    nativeScheduler = mode.getValue();
  evalScheduler = nativeScheduler == schedule::NativeSchedulerMode::Eval;
  // Toggle coverage and SAIF record every committed transition of the roots
  // they observe (IEEE 1800-2023 19.5, IEEE 1801-2018 Annex I). The generated
  // eval form stores those roots and toggles its clocks without publishing
  // the transitions, so it is not used for a design with such an observer.
  module.walk([&](Operation *operation) {
    if (isa<sim::SimStorageDeclOp, sim::SimNetDeclOp>(operation) &&
        sim::hasTransitionObservers(operation)) {
      transitionObservers = true;
      return WalkResult::interrupt();
    }
    return WalkResult::advance();
  });
  if (evalScheduler && transitionObservers)
    return emitError(module.getLoc())
           << "the eval scheduler does not record transitions for toggle "
              "coverage or SAIF; use --native-scheduler=auto or aot";
  // Decline it before the analyses that keep work on the runtime for a
  // possible eval plan run.
  if (transitionObservers &&
      nativeScheduler == schedule::NativeSchedulerMode::Auto &&
      !::talos::schedule::has<
          ::talos::schedule::Field::NativeSchedulerEvalDeclined>(module)) {
    native::reportFallback(module, {"eval-disabled",
                                    "transition-observers",
                                    {},
                                    module.getLoc(),
                                    std::nullopt,
                                    {}});
    ::talos::schedule::set<
        ::talos::schedule::Field::NativeSchedulerEvalDeclined>(
        module, UnitAttr::get(module.getContext()));
  }

  return success();
}

LogicalResult NativePipelineAnalysis::planActors() {
  module.walk([](sim::SimDPICallOp call) {
    schedule::remove<schedule::Field::EvalInlineWordImport>(call);
  });
  if (bytecodeOnly)
    return success();
  // AOT planning only reads design symbols. Share their lookup table across
  // actor/body and transitive-call queries. Do not reuse it after lowering
  // creates or replaces function symbols.
  SymbolTableCollection planningSymbols;
  // Fixed root-spawn captures are useful independently of scheduler
  // selection: replacing a proven-unique storage capture with its context
  // lookup exposes a constant stable handle to direct-state lowering.  The
  // AOT analysis also records dynamic/duplicate actors, so the same proof is
  // safe for the generic scheduler.
  sim::forEachDesignOp(module, [&](sim::SimFuncOp function) {
    native::remove<native::RuntimePublicationCertified>(function);
    native::remove<native::RankedSignalWriter>(function);
  });
  aotEligibility = analysis::NativeAOTAnalysis::compute(module);
  if (!vpi.allowsWrite() && !hasLanguageOverride &&
      !hasDynamicLanguageOverride &&
      !sim::has<sim::metadata::SnapshotPublications>(module))
    for (auto &[actor, cause] : aotEligibility.getRuntimeCheckpointCauses())
      if (auto cut = dyn_cast_if_present<sim::SimSuspendDelayOp>(cause.blocker);
          cut && (schedule::has<schedule::Field::ActivePreemptionAfter>(cut) ||
                  schedule::has<schedule::Field::ActivePreemptionRuns>(cut)))
        rankedActiveActors.insert(actor);
  for (Operation *actor : rankedActiveActors)
    native::mark<native::RankedSignalWriter>(actor);
  for (const auto &entry : analyses) {
    auto function = dyn_cast_if_present<sim::SimFuncOp>(entry.first);
    IntegerAttr codeUnit =
        function ? function.getCodeUnitIdAttr() : IntegerAttr{};
    if (!function || !codeUnit)
      continue;
    // Preserve the full Clause 31.9.1 structural proof across later CFG and
    // coroutine rewrites. Input IR cannot forge this internal certificate: it
    // is cleared above and recreated only after the exact commit audit.
    if (analysis::isNegativeTimingDelayCommit(function) ||
        aotEligibility.getRuntimeCheckpointActors().contains(function))
      native::mark<native::RuntimePublicationCertified>(function);
  }
  if (runtime::has<runtime::BytecodeImage>(module)) {
    auto missingBytecode = [](Operation *function) {
      return !runtime::has<runtime::BytecodeFunction>(function);
    };
    for (const auto &[function, blocks] : aotEligibility.getBytecodeFragments())
      if (!blocks.empty() &&
          aotEligibility.getActorSlots().contains(function) &&
          missingBytecode(function))
        return function->emitError(
            "native fallback requires retained bytecode");
    for (Operation *function : aotEligibility.getRuntimeCheckpointActors())
      if (missingBytecode(function))
        return function->emitError(
            "runtime checkpoint requires retained bytecode");
  }
  for (Operation *operation : aotEligibility.getRuntimeCheckpointActors()) {
    auto function = dyn_cast_if_present<sim::SimFuncOp>(operation);
    IntegerAttr codeUnit =
        function ? function.getCodeUnitIdAttr() : IntegerAttr{};
    auto analyzed = analyses.find(operation);
    if (!function || !codeUnit || analyzed == analyses.end())
      return module.emitError(
                 "runtime-observed source writer has no process analysis"),
             failure();
    // IEEE 1800-2017 Clauses 31.7 and 31.9.1 require runtime-owned timing
    // observers to see their primary/source publication in the same scheduler
    // cohort. Keep every activation of an overlapping writer behind an exact
    // cold checkpoint so the generic scheduler performs the publication and
    // wakeup before the generated island is retried.
    for (const ProcessSuspension &suspension :
         analyzed->second->getSuspensions())
      runtimeCheckpointContinuations.insert(
          {codeUnit.getUInt(), suspension.continuationID});
    checkpointOnlyActors.insert(codeUnit.getUInt());
    if (native::isFallbackReportEnabled(module)) {
      auto cause = aotEligibility.getRuntimeCheckpointCauses().lookup(operation);
      native::reportFallback(
          module, {"checkpoint", "runtime-checkpoint-actor",
                   function.getSymName(), function.getLoc(),
                   cause.blocker ? std::optional<Location>(
                                       cause.blocker->getLoc())
                                 : std::nullopt,
                   cause.reason});
    }
  }
  if (nativeScheduler == schedule::NativeSchedulerMode::Eval && metadataDesign)
    for (sim::SimFuncOp actor :
         analysis::collectInWalkOrder<sim::SimFuncOp>(metadataDesign)) {
      if (!aotEligibility.getRuntimeCheckpointActors().contains(actor))
        continue;
      auto cause = aotEligibility.getRuntimeCheckpointCauses().lookup(actor);
      firstCheckpoint = FirstCheckpoint{actor.getLoc(),
                                        cause.blocker ? cause.blocker->getLoc()
                                                      : actor.getLoc(),
                                        cause.reason};
      break;
    }
  // SimFunc operations may be rebuilt by two-state specialization and packed
  // lowering. Preserve the analysis actor identity as a stable code-unit join
  // instead of retaining Operation pointers across those rewrite boundaries.
  for (const auto &[operation, slot] : aotEligibility.getActorSlots()) {
    auto actor = dyn_cast_if_present<sim::SimFuncOp>(operation);
    IntegerAttr codeUnit = actor ? actor.getCodeUnitIdAttr() : IntegerAttr{};
    if (!codeUnit)
      continue;
    auto [found, inserted] =
        aotActorSlotsByCodeUnit.try_emplace(codeUnit.getUInt(), slot);
    if (!inserted && found->second != slot)
      return actor.emitOpError("has a duplicate AOT code-unit identity");
  }
  if (nativeScheduler != schedule::NativeSchedulerMode::Generic) {
    bool forcedAOT =
        nativeScheduler == schedule::NativeSchedulerMode::AOT || evalScheduler;
    useAOT = aotEligibility.isEligible() &&
             (forcedAOT || aotEligibility.isAOTCostEffective());
    // A writable VPI can force state from an end-of-compile callback, before
    // the first process runs (38.34), and only the guarded plans of static
    // specialization keep the generated
    // coordinator's readiness coherent with that. Lower levels leave those
    // plans off, so there the generic scheduler runs the design.
    if (useAOT && vpi.requiresPublicationGuards() && !staticSpecialization) {
      if (forcedAOT)
        return module.emitError("native AOT scheduling with a writable VPI "
                                "requires static specialization");
      useAOT = false;
    }
  }
  // IEEE 1800-2017 16.14 and Clause 31 coordinators deliberately retain cohort
  // ordering in a runtime-owned actor. Forced-hybrid eligibility alone also
  // covers other cold assertion shapes, so only matching static-superstep
  // metadata certifies a closed native eval island.
  bool certifiedStaticSuperstep = false;
  if (staticSuperstep && useAOT) {
    ArrayAttr actors = staticSuperstep.getActors();
    if (actors.size() != aotEligibility.getActorSlots().size()) {
      auto diagnostic = module.emitError(
          "native lowering rejected stale static-superstep actor inventory");
      diagnostic << " (planned=" << actors.size()
                 << ", current=" << aotEligibility.getActorSlots().size()
                 << ')';
      for (Attribute attribute : actors) {
        auto actor = dyn_cast<FlatSymbolRefAttr>(attribute);
        auto function = actor ? planningSymbols.lookupSymbolIn<sim::SimFuncOp>(
                                    metadataDesign, actor)
                              : nullptr;
        if (function && !aotEligibility.getActorSlots().contains(function))
          diagnostic << "; no longer admitted: " << actor;
      }
      return failure();
    }
    for (auto [slot, attribute] : llvm::enumerate(actors)) {
      auto actor = dyn_cast<FlatSymbolRefAttr>(attribute);
      sim::SimFuncOp function =
          actor ? planningSymbols.lookupSymbolIn<sim::SimFuncOp>(metadataDesign,
                                                                 actor)
                : nullptr;
      auto planned =
          function
              ? aotEligibility.getActorSlots().find(function.getOperation())
              : aotEligibility.getActorSlots().end();
      if (!function || planned == aotEligibility.getActorSlots().end() ||
          planned->second != slot)
        return module.emitError(
            "native lowering rejected stale static-superstep actor order");
    }
    certifiedStaticSuperstep = true;
  }
  // IEEE 1800-2023 4.4-4.7 requires common region arbitration, not a common
  // executor for unrelated processes. Eval can require a certified static
  // island while leaving testbench strings, real values and task control at
  // their existing runtime boundaries. The actor inventory above and final
  // eval call-closure verification still reject an incomplete hot closure.
  // The legacy AOT executor has no equivalent island contract.
  bool forcedAOT =
      nativeScheduler == schedule::NativeSchedulerMode::AOT || evalScheduler;
  if (forcedAOT && !aotEligibility.isFullyEligible() &&
      !aotEligibility.isForcedHybridEligible() &&
      !(evalScheduler && certifiedStaticSuperstep)) {
    if (module
            .walk([](sim::SimProceduralPathRegisterOp path) {
              if (!isa<sim::RefType>(path.getDestination().getType()))
                return WalkResult::advance();
              emitError(path.getLoc())
                  << "use automatic scheduling for module path delays on "
                     "variables";
              return WalkResult::interrupt();
            })
            .wasInterrupted())
      return failure();
    InFlightDiagnostic diagnostic =
        emitError(module.getLoc())
        << "design is ineligible for native AOT scheduling: ";
    if (aotEligibility.getReasons().empty())
      diagnostic << "no statically schedulable process actors";
    else
      llvm::interleaveComma(aotEligibility.getReasons(), diagnostic);
    return failure();
  }
  // The legacy hybrid AOT scheduler must retain generic fanout for its cold
  // coordinator. Only eval has the explicit island ABI and periodic overlap
  // guard needed to execute the residual closure directly. Fully eligible
  // designs retain independent static capabilities even when a focused
  // conversion pipeline did not run the optional superstep planner.
  // An interleaved frame still needs shared Active arbitration when every
  // actor has a native executor (1800-2023 4.6(a), 4.7).
  // Even when every HDL actor compiles, a foreign caller can enter the
  // design at runtime. The shared calendar can arbitrate those boundaries
  // while the closed native actors retain their individual executors.
  bool readForeignCalendar =
      certifiedStaticSuperstep &&
      native::has<native::ReadableEvalState>(module) && !vpi.allowsWrite() &&
      native::has<native::ClosedExecutable>(module) &&
      runtime::hasCallableDPIExports(runtime::getExecutionFlags(module)) &&
      hasOnlyConstantDPIQueryExports(module);
  constantDPIQueryExports = readForeignCalendar;
  staticEvalIsland = certifiedStaticSuperstep &&
                     (evalScheduler ||
                      nativeScheduler == schedule::NativeSchedulerMode::Auto) &&
                     (!aotEligibility.isFullyEligible() ||
                      readForeignCalendar || !rankedActiveActors.empty() ||
                      schedule::has<schedule::Field::ForceGenericNBA>(module));
  closedStaticIsland = aotEligibility.isFullyEligible() || staticEvalIsland;
  cleanSuperstep = certifiedStaticSuperstep && closedStaticIsland;

  return success();
}

LogicalResult NativePipelineAnalysis::planSchedule() {
  if (bytecodeOnly)
    return success();
  bool checkDirectWork = false;
  SmallVector<sim::SimFuncOp> directCandidates;
  SymbolTableCollection planningSymbols;
  // capability.  The specialization analysis has already proved each root's
  // fixed descriptor, width, and native-plane offset.  Make those facts
  // available to generic and hybrid lowering as well; dynamic handles still
  // use the validating runtime helpers and writable VPI roots retain their
  // generated guards.
  // Read-only VPI is a reflection capability, not an always-live observer.
  // Explicit VPI/DPI calls are safe points and design reads consult the
  // generated plan's canonical plane directly. Full VPI uses guarded
  // specialization. Ordinary force/release targets already have guarded root
  // policies; an unresolved target guards every storage root. Preserve those
  // exact policies instead of disabling unrelated direct accesses. IEEE
  // 1800-2023 10.6.2 still requires forced writes and release to use the
  // runtime path, including retained continuous values. Dynamic override
  // ownership is not covered by the static root inventory and remains
  // conservative. The separate net/driver authorization above retains its
  // resolution barrier.
  directStaticState = staticSpecialization && vpi.hasComputeGraph() &&
                      !hasDynamicLanguageOverride &&
                      (!stateLayout->directHandles.empty() ||
                       !stateLayout->guardedHandles.empty());
  if (useAOT && closedStaticIsland) {
    staticControl = vpi.hasComputeGraph();
    staticFanoutMetadata = vpi.hasComputeGraph();
    // IEEE 1800-2023 9.4.2, 38.34, 38.36: writes change values, not the
    // elaborated sensitivity graph. Live observation revokes the runtime
    // lease; force/release and deposits retain their publication barriers.
    staticFanout = vpi.hasComputeGraph();
    staticNBA = staticSpecialization && !stateLayout->nbaHandles.empty() &&
                !schedule::has<schedule::Field::ForceGenericNBA>(module);
  }
  if (staticFanoutMetadata) {
    FailureOr<NativeStaticFanoutPlan> fanout = buildNativeStaticFanoutPlan(
        module, *stateLayout, aotEligibility.getActorSlots(),
        aotEligibility.getBytecodeFragments(),
        aotEligibility.getRuntimeOwnedFanoutActors(),
        aotEligibility.getRuntimeCheckpointActors(), rankedActiveActors, true,
        staticEvalIsland, activationInputs);
    if (failed(fanout))
      return failure();
    staticFanoutPlan = std::move(*fanout);
    if (detailedTiming && staticEvalIsland && staticFanoutPlan.exact &&
        !rankedActiveActors.empty())
      llvm::errs() << "talos ranked Active waits: actors="
                   << rankedActiveActors.size() << " static-rows="
                   << llvm::count_if(staticFanoutPlan.entries, [](auto &row) {
                        return row.reserved & TALOS_RT_FANOUT_RANKED_WAIT;
                      }) << '\n';
    staticFanoutMetadata &= staticFanoutPlan.exact;
    staticFanout &= staticFanoutPlan.exact;
    if (staticFanoutPlan.exact) {
      stateLayout->transitionHandlesExact = true;
      for (uint32_t staticState : staticFanoutPlan.runtimeTransitionStates)
        stateLayout->transitionHandles.insert(staticState);
      for (const talos_rt_static_fanout_entry &entry : staticFanoutPlan.entries)
        stateLayout->transitionHandles.insert(entry.static_state);
      // Toggle coverage observes every committed transition even when the
      // exact language-level fanout is empty. Keep a notification at covered
      // roots; the runtime's static fast path records it before its fanout-only
      // early return.
      module.walk([&](Operation *operation) {
        if (!sim::hasTransitionObservers(operation))
          return;
        const uint64_t *handle = nullptr;
        if (auto storage = dyn_cast<sim::SimStorageDeclOp>(operation)) {
          auto found = stateLayout->storage.find(storage.getId());
          if (found != stateLayout->storage.end())
            handle = &found->second;
        } else if (auto net = dyn_cast<sim::SimNetDeclOp>(operation)) {
          auto found = stateLayout->nets.find(net.getId());
          if (found != stateLayout->nets.end())
            handle = &found->second;
        }
        if (!handle)
          return;
        talos_rt_stable_handle_v1 decoded{};
        if (talos_rt_stable_handle_decode(*handle, &decoded) &&
            decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC)
          stateLayout->transitionHandles.insert(decoded.id);
      });
      // Procedural specify-path source watchers run synchronously on source
      // signal transitions (IEEE 1800-2023 30.4.3, 30.5.3). Rules are
      // registered only in RootInitializer, so avoid walking the whole module.
      for (auto design : module.getOps<sim::SimDesignOp>())
        for (auto func : design.getBody().front().getOps<sim::SimFuncOp>()) {
          if (func.getEntryKind() != sim::EntryKind::RootInitializer)
            continue;
          func.walk([&](sim::SimProceduralPathRegisterOp reg) {
            for (Value input : reg.getInputs()) {
              while (Operation *def = input.getDefiningOp()) {
                if (auto ex = dyn_cast<sim::SimNetExtractOp>(def))
                  input = ex.getInput();
                else if (auto ex = dyn_cast<sim::SimRefExtractOp>(def))
                  input = ex.getInput();
                else
                  break;
              }
              const uint64_t *handle = nullptr;
              if (auto net = input.getDefiningOp<sim::SimContextNetOp>()) {
                auto found = stateLayout->nets.find(net.getId());
                if (found != stateLayout->nets.end())
                  handle = &found->second;
              } else if (auto storage =
                             input.getDefiningOp<sim::SimContextStorageOp>()) {
                auto found = stateLayout->storage.find(storage.getId());
                if (found != stateLayout->storage.end())
                  handle = &found->second;
              }
              if (!handle)
                continue;
              talos_rt_stable_handle_v1 decoded{};
              if (talos_rt_stable_handle_decode(*handle, &decoded) &&
                  decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC)
                stateLayout->transitionHandles.insert(decoded.id);
            }
          });
          break;
        }
    }
  }
  if (useAOT) {
    FailureOr<SmallVector<NativePeriodicClock>> clocks =
        buildNativePeriodicClockPlan(module, *stateLayout,
                                     aotEligibility.getActorSlots());
    if (failed(clocks))
      return failure();
    periodicClocks = std::move(*clocks);
    // Both the calendar choice and the final projection use the same
    // physical writers. Compute their proofs once, before either alias plan.
    stateLayout->clockFacts = buildNativeClockInferencePlan(
        module, *stateLayout, aotEligibility.getActorSlots(), periodicClocks);
    if (periodicClocks.empty())
      native::reportFallback(module, {"clock-loop-disabled",
                                      "no-clock-process",
                                      {},
                                      std::nullopt,
                                      std::nullopt,
                                      {}});
  }
  // State, NBA, and fanout are independent capabilities. Direct access is
  // selected per operation by resolveDirectStaticStateRange; a wide or
  // otherwise generic root does not prevent an independent narrow root from
  // using generated planes.
  if ((nativeScheduler == schedule::NativeSchedulerMode::Auto ||
       evalScheduler) &&
      metadataDesign) {
    // An unpromoted automatic reference needs a runtime activation frame
    // (IEEE 1800-2023 6.21). Keep its complete owner at a checkpoint before
    // certifying NBA ownership; a helper's local packed temporary must not
    // introduce allocation/load calls into the runtime-free eval closure.
    analysis::HandleDataflowAnalysis provenanceAnalysis(metadataDesign);
    llvm::DenseSet<uint64_t> runtimeObservedNets;
    for (const auto &net : stateLayout->netLayouts)
      if (staticFanoutPlan.runtimeTransitionStates.contains(net.handleID))
        runtimeObservedNets.insert(net.id);
    for (const auto &[canonical, component] :
         stateLayout->connectivityComponents) {
      (void)canonical;
      if (llvm::any_of(component, [&](const auto &bit) {
            return runtimeObservedNets.contains(bit.net);
          }))
        for (const auto &bit : component)
          runtimeObservedNets.insert(bit.net);
    }
    bool hasObserver = false;
    bool assertionObservers = true;
    // The first process that keeps the clock loop from sharing its slots with
    // the runtime, for the fallback report.
    sim::SimFuncOp unsharedObserver;
    sim::SimSuspendDelayOp unsharedDelay;
    AssertionInputs assertionInputs;
    bool hasStartupDelay = false;
    bool hasInactiveDelay = false;
    bool hasComputedDelay = false;
    unsigned explainedObservers = 0, explainedDelays = 0;
    const auto monitors =
        analysis::MonitorWatchAnalysis::compute(metadataDesign);
    sim::forEachDesignOp(metadataDesign, [&](sim::SimFuncOp function) {
      // The end of a time slot evaluates the arguments of a watched monitor
      // (IEEE 1800-2023 21.2.3).
      if (function.getEntryKind() == sim::EntryKind::Observer &&
          !monitors.isArgument(function)) {
        hasObserver = true;
        // A disable iff predicate reads the current publication image on
        // every transition of its inputs (IEEE 1800-2023 16.12,
        // lrm-2023.txt:28807-28829). Only admit
        // predicates whose complete read set uses the runtime publication
        // bridge. The planes remain separate for these readers.
        ArrayAttr effects = function.getEffectSummaryAttr();
        assertionObservers &=
            effects &&
            schedule::has<schedule::Field::ConcurrentCancelObserver>(
                function) &&
            llvm::all_of(
                effects.getAsRange<schedule::ComputeEffectAttr>(),
                [&](schedule::ComputeEffectAttr effect) {
                  using Resource = schedule::ComputeResourceKind;
                  auto resource = effect.getResource();
                  bool net = resource == Resource::Net;
                  bool supportedResource =
                      resource == Resource::Storage || net;
                  if (effect.getEffect() != schedule::ComputeEffectKind::Read ||
                      !supportedResource ||
                      effect.getTarget() !=
                          schedule::ComputeTargetKind::Descriptor ||
                      effect.getDynamic() || effect.getDeferred() ||
                      !effect.getWidth())
                    return false;
                  // NativeStateLayoutAnalysis.cpp allocates storage and net
                  // handles from one static ID space. NativePlanning.cpp
                  // records those decoded IDs in runtimeTransitionStates so
                  // transitions still reach runtime subscriptions.
                  const auto &handles =
                      net ? stateLayout->nets : stateLayout->storage;
                  auto handle = handles.find(effect.getDescriptor());
                  auto &inputs =
                      net ? assertionInputs.nets : assertionInputs.storage;
                  inputs.insert(effect.getDescriptor());
                  talos_rt_stable_handle_v1 decoded{};
                  return handle != handles.end() &&
                         talos_rt_stable_handle_decode(handle->second,
                                                       &decoded) &&
                         decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC &&
                         staticFanoutPlan.runtimeTransitionStates.contains(
                             decoded.id);
                });
        if (!assertionObservers && !unsharedObserver)
          unsharedObserver = function;
        if (detailedTiming && explainedObservers++ < 3)
          llvm::errs() << "talos eval runtime-calendar observer: actor="
                       << function.getSymName()
                       << " source=" << function.getLoc() << '\n';
      }
    });
    bool hasEventWatch = false;
    metadataDesign.walk([&](Operation *op) {
      if (auto watch = dyn_cast<sim::SimManagedWatchOp>(op))
        hasEventWatch |= watch.getKind() == sim::ManagedWatchKind::Event;
      auto delay = dyn_cast<sim::SimSuspendDelayOp>(op);
      if (!delay)
        return;
      auto role = analysis::classifyDelay(delay, aotEligibility);
      if (role.mayBeZero) {
        hasStartupDelay |= role.startup;
        hasComputedDelay |= !role.constant;
        staticFanoutPlan.computedFrameDelay |=
            role.runtimeFrame && !role.constant;
        hasInactiveDelay |= role.unshared;
        if (hasInactiveDelay && !unsharedDelay)
          unsharedDelay = delay;
        if (detailedTiming && explainedDelays++ < 3)
          llvm::errs() << "talos eval runtime-calendar delay: actor="
                       << delay->getParentOfType<sim::SimFuncOp>().getSymName()
                       << " kind="
                       << (role.activeHandoff ? "active-handoff"
                           : role.constant    ? "zero"
                                              : "nonconstant")
                       << " source=" << delay.getLoc() << '\n';
      }
    });
    runtime::ExecutionFlags flags = runtime::getExecutionFlags(module);
    const bool callableExports = runtime::hasCallableDPIExports(flags);
    if (callableExports && !constantDPIQueryExports)
      constantDPIQueryExports = hasOnlyConstantDPIQueryExports(module);
    // A procedural sample() runs at the call and has no event of its own
    // (IEEE 1800-2023 19.3, 19.8). Only instrumentation and event-driven
    // sampling need the coverage restriction on sharing.
    bool coverage = runtime::bitEnumContainsAny(
        flags, runtime::ExecutionFlags::CoverageSchema);
    bool coverageBlocksSharing =
        coverage &&
        (cov::has<cov::Metrics>(module) ||
         metadataDesign
             .walk([](Operation *op) {
               return isa<sim::SimCovergroupClockEventRegisterOp,
                          sim::SimCovergroupBlockEventRegisterOp>(op)
                          ? WalkResult::interrupt()
                          : WalkResult::advance();
             })
             .wasInterrupted());
    // IEEE 1800-2023 4.4, 4.6, 9.4.2: a runtime clock consumer prevents
    // exclusive calendar ownership, not execution of an independent closure.
    // The writer checkpoints below retain every required runtime publication;
    // final call-closure verification certifies the remaining generated work.
    // A coordinator currently drains its NBA queue as one transaction. A
    // zero/dynamic delay outside the supported runtime cases above could
    // require an intervening Inactive region (LRM 4.4-4.5).
    bool canShare =
        cleanSuperstep && staticFanoutPlan.exact && assertionObservers &&
        !hasInactiveDelay && (!callableExports || constantDPIQueryExports) &&
        !coverageBlocksSharing;
    struct UnsharedCause {
      StringRef reason;
      sim::SimFuncOp process;
      std::optional<Location> location;
    };
    SmallVector<UnsharedCause> unsharedCauses;
    if (hasInactiveDelay)
      unsharedCauses.push_back(
          {"zero-or-computed-delay",
           unsharedDelay->getParentOfType<sim::SimFuncOp>(),
           unsharedDelay.getLoc()});
    if (!assertionObservers)
      unsharedCauses.push_back({"wait-on-an-expression", unsharedObserver,
                                unsharedObserver.getLoc()});
    if (callableExports && !constantDPIQueryExports)
      unsharedCauses.push_back(
          {"exported-dpi-subroutine", {}, findExportLocation(module)});
    if (coverageBlocksSharing)
      unsharedCauses.push_back({"coverage", {}, std::nullopt});
    if (!cleanSuperstep)
      unsharedCauses.push_back({"no-static-superstep", {}, std::nullopt});
    if (!canShare && staticFanoutPlan.exact && !periodicClocks.empty())
      for (const UnsharedCause &cause : unsharedCauses)
        sim::reportProcessFallback(module, "clock-loop-unshared", cause.reason,
                                   cause.process, cause.location, {});
    // A split waiter needs the shared calendar even when its only events
    // are data changes after the clock edge (IEEE 1800-2023 4.5, 9.4.2).
    bool split = aotEligibility.splitsWaiters();
    bool runtimeCalendar =
        canShare && staticEvalIsland && (split || !hasStartupDelay);
    // A computed deadline or an event-triggered watch alone makes the design a
    // partial island. The exclusive loop hands back a deadline at or before the
    // next edge (IEEE 1800-2023 4.5, 9.4.1), and named events are triggered on
    // the runtime side (10.3, 15.5.3). Keep sharing for independent reasons and
    // whenever a generated transition could reach the runtime (9.4.2). An
    // event-triggered watch is itself no reason to share: the exclusive loop
    // ends at every time step in which the runtime triggers such an event.
    if (canShare && staticEvalIsland && !split &&
        (staticFanoutPlan.computedFrameDelay ||
         (runtimeCalendar && hasEventWatch)))
      runtimeCalendar =
          periodicClocks.empty() || callableExports ||
          !rankedActiveActors.empty() ||
          schedule::has<schedule::Field::ForceGenericNBA>(module) ||
          hasObserver || hasPostponedObservers ||
          runtime::bitEnumContainsAny(
              flags, runtime::ExecutionFlags::PreponedSnapshot) ||
          hasRuntimeEventWait(*this, provenanceAnalysis, planningSymbols);
    if (canShare && !runtimeCalendar && !periodicClocks.empty()) {
      // An AOT frame need not have a generated eval body. Both dynamic
      // runtime subscriptions and later-region static fanout can keep the
      // exclusive loop in bootstrap forever. Look only at clock sources:
      // an unrelated data waiter should not force a drain on every edge.
      auto &watched = staticFanoutPlan.runtimeWatches;
      DenseMap<uint32_t, sim::SimFuncOp> actors;
      for (auto [op, slot] : aotEligibility.getActorSlots())
        actors.try_emplace(slot, cast<sim::SimFuncOp>(op));
      for (const auto &entry : staticFanoutPlan.entries)
        if (hasRuntimeRegionWait(actors.at(entry.actor_slot),
                                 entry.continuation))
          watched[entry.static_state].push_back(
              {entry.low_bit, entry.bit_width, entry.edge});
      auto watches = [&](uint32_t state, uint64_t offset) {
        auto it = watched.find(state);
        if (it == watched.end())
          return false;
        const auto *bound = stateLayout->findBound(state);
        if (!bound || offset < bound->offset)
          return true;
        uint64_t bit = offset - bound->offset;
        return llvm::any_of(it->second, [&](const auto &range) {
          return bit >= range.low && bit - range.low < range.width;
        });
      };
      runtimeCalendar = llvm::any_of(periodicClocks, [&](auto clock) {
        return watches(clock.getStaticState(), clock.getBitOffset());
      });
      if (!runtimeCalendar && !watched.empty()) {
        // Only copies admitted without a shared calendar can keep the
        // exclusive loop in bootstrap. Read projections are chosen later.
        auto aliases = buildNativePeriodicAliasPlan(
            module, *stateLayout, aotEligibility.getActorSlots(),
            periodicClocks);
        if (failed(aliases))
          return failure();
        runtimeCalendar = llvm::any_of(*aliases, [&](auto alias) {
          return watches(alias.getTargetStaticState(),
                         alias.getTargetBitOffset());
        });
        if (!runtimeCalendar)
          runtimeCalendar =
              llvm::any_of(staticFanoutPlan.entries, [&](const auto &entry) {
                return talos_rt_is_change_wait(entry.edge) &&
                       watchesPeriodicSource(*stateLayout, periodicClocks,
                                             *aliases, entry) &&
                       drivesWatchedEdge(*stateLayout, staticFanoutPlan,
                                         runtimeObservedNets,
                                         actors.at(entry.actor_slot));
              });
      }
      staticEvalIsland |= runtimeCalendar;
    }
    // A generated body that stops at an Active handoff keeps its operands in
    // generated code, so only the coordinator can run its rest (IEEE 1800-2023
    // 4.7). The runtime may call the coordinator at any point of a time step
    // only with a shared calendar. A design that cannot share it gets no
    // generated eval plan.
    sim::SimFuncOp handoffActor;
    sim::forEachDesignOp(metadataDesign, [&](sim::SimFuncOp actor) {
      if (!handoffActor &&
          schedule::has<schedule::Field::EvalHandoffBodies>(actor))
        handoffActor = actor;
    });
    // Only Auto honors the marker of a declined eval schedule.
    const bool evalPossible =
        evalScheduler ||
        (nativeScheduler == schedule::NativeSchedulerMode::Auto &&
         !schedule::has<schedule::Field::NativeSchedulerEvalDeclined>(module));
    if (handoffActor && !runtimeCalendar && evalPossible && cleanSuperstep &&
        staticFanoutPlan.exact) {
      runtimeCalendar = canShare;
      staticEvalIsland |= runtimeCalendar;
      if (!canShare) {
        const UnsharedCause &cause = unsharedCauses.front();
        const std::string process = sim::describeProcess(handoffActor);
        if (evalScheduler) {
          InFlightDiagnostic error = emitError(handoffActor.getLoc());
          error << process
                << " stops at an Active handoff, so the eval schedule has to "
                   "share its calendar with the runtime";
          Diagnostic &note =
              error.attachNote(cause.location.value_or(handoffActor.getLoc()));
          note << "it cannot: ";
          if (cause.process)
            note << sim::describeProcess(cause.process) << ": ";
          note << native::describeFallbackReason(cause.reason);
          return error;
        }
        unsharedEval = native::FallbackRecord{"eval-disabled",
                                              "unshared-active-handoff",
                                              handoffActor.getSymName(),
                                              handoffActor.getLoc(),
                                              cause.location,
                                              cause.reason.str(),
                                              process};
      }
    }
    // A coordinator with its own calendar commits the NBAs without telling the
    // runtime, which has to see each clocking event for a later `##0` or drive
    // (IEEE 1800-2023 14.10, 14.11, 14.16). The runtime would never run it
    // while it tracks such an event, so an eval plan shares its calendar or is
    // no use to the design.
    if (!runtimeCalendar && !unsharedEval && evalPossible && cleanSuperstep &&
        staticFanoutPlan.exact)
      for (auto [state, location] : staticFanoutPlan.clockingEventStates) {
        if (!stateLayout->nbaHandles.contains(state))
          continue;
        if (canShare)
          staticEvalIsland = runtimeCalendar = true;
        else if (!evalScheduler)
          unsharedEval =
              native::FallbackRecord{"eval-disabled",
                                     "unshared-clocking-event",
                                     {},
                                     location,
                                     unsharedCauses.front().location,
                                     unsharedCauses.front().reason.str()};
        break;
      }
    bool directNetsWithOverrides =
        hasLanguageOverride &&
        llvm::any_of(stateLayout->netLayouts, [&](const auto &net) {
          return stateLayout->directHandles.contains(net.handleID);
        });
    DenseSet<uint32_t> orderedOutput;
    if (directNetsWithOverrides)
      orderedOutput = competingOutputSlots(*this);
    // A shared helper cannot publish under a calling actor's identity.
    // Keep the sites for path probes as well as fallback reports.
    using Blockers = SmallVector<Operation *, 2>;
    DenseMap<Operation *, Blockers> runtimeBodies, runtimeHelpers;
    std::optional<DenseSet<StringAttr>> calledFunctions;
    bool reportFallbacks = native::isFallbackReportEnabled(module);
    // Values with managed handles (strings, queues, mailboxes, semaphores,
    // class objects, ...) and design storage roots holding one. Static
    // specialization never makes such a root direct state (it admits fixed
    // packed integer or logic roots only), so any access to one, also to its
    // packed fields, is a runtime state access. An unknown layout counts as
    // managed, as there.
    DenseMap<Type, bool> managedTypes;
    auto holdsManaged = [&](Type type) {
      auto [entry, inserted] = managedTypes.try_emplace(type, false);
      if (inserted) {
        SmallVector<uint64_t, 2> offsets;
        entry->second =
            !sim::getManagedHandleOffsets(type, offsets) || !offsets.empty();
      }
      return entry->second;
    };
    DenseSet<uint64_t> managedRoots, stringRoots;
    for (auto storage :
         metadataDesign.getBody().front().getOps<sim::SimStorageDeclOp>()) {
      if (holdsManaged(storage.getType()))
        managedRoots.insert(storage.getId());
      if (isa<sim::StringType>(storage.getType()))
        stringRoots.insert(storage.getId());
    }
    DenseMap<Operation *, std::unique_ptr<analysis::NativeHotPathReachability>>
        hotPaths;
    // A non-context import can have foreign side effects, but cannot reenter
    // SV or access other design state (35.5.1.3). Only use the actual
    // generated activation, never a route probe. Keep task/managed frames,
    // NBA prefixes, and designs with a foreign observation boundary on the
    // ordinary checkpoint path.
    // Set once it is known whether the calendar is shared.
    bool inlineWordImports = false;
    auto hotFor =
        [&](sim::SimFuncOp function) -> analysis::NativeHotPathReachability & {
      auto &entry = hotPaths[function];
      if (!entry)
        entry = std::make_unique<analysis::NativeHotPathReachability>(function);
      return *entry;
    };
    struct ActivationNeeds {
      bool runtime = false;
      bool rejected = false;
      bool observedEnd = false;
      Operation *operation = nullptr;
      // The function and everything that it can call.
      SmallVector<sim::SimFuncOp> closure;
      // The blocks to cut if only the paths through them need the runtime.
      DenseSet<Block *> cuts;
    };
    // What `function` needs, which runs an activation of `actor`: one of its
    // eval bodies (its activation entry, or the continuation of one of its
    // Active handoffs), or the actor itself when the generated evaluator runs
    // its own body. The answer depends on runtimeCalendar; the caches have to
    // be cleared when that changes.
    auto classifyActivation = [&](sim::SimFuncOp actor,
                                  sim::SimFuncOp function) {
      bool evalBody = function != actor;
      ActivationNeeds needs;
      // IEEE 1800-2023 9.7: only the runtime can end a process for status()
      // and await().
      needs.observedEnd =
          aotEligibility.getObservedEndActors().contains(actor.getOperation());
      needs.runtime = needs.observedEnd;
      DenseMap<Operation *, SmallVector<sim::SimCallOp, 2>> callers;
      SmallVector<Operation *> blockedHelpers;
      SmallVector<sim::SimFuncOp> pending{function};
      llvm::SmallPtrSet<Operation *, 8> visited;
      while (!pending.empty()) {
        sim::SimFuncOp current = pending.pop_back_val();
        if (!visited.insert(current.getOperation()).second)
          continue;
        needs.closure.push_back(current);
        auto &cache = current == function ? runtimeBodies : runtimeHelpers;
        needs.rejected |=
            schedule::has<schedule::Field::EvalClosureRejected>(current);
        auto [classification, inserted] = cache.try_emplace(current);
        if (inserted) {
          analysis::LocalStorageAnalysis locals(current);
          analysis::StorageWriteAnalysis writeAnalysis(
              current, provenanceAnalysis.analyze(current), false);
          const auto &provenance = writeAnalysis.getHandles().facts;
          // Whether a static state handle has a direct-state certificate
          // (planState), which the generated evaluator's loads require.
          auto certified = [&](const auto &handles, uint64_t descriptor,
                               bool allowGuarded) {
            auto handle = handles.find(descriptor);
            talos_rt_stable_handle_v1 decoded{};
            return handle != handles.end() &&
                   talos_rt_stable_handle_decode(handle->second, &decoded) &&
                   decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC &&
                   stateLayout->canAddress(decoded.id, allowGuarded);
          };
          // A guarded root's direct dynamic store runs only in the clean
          // eval clone, which the owner guard enters only while none of the
          // owner's roots is watched, dirty or deoptimized: a put, force or
          // release before the activation has either marked its root dirty
          // or, for a deposit, already reached the state planes (38.34,
          // 10.6.2). The store then acts as a static store to the root
          // would. A continuous assignment's contribution must also survive
          // for a later release (10.6.2); the direct store keeps it in the
          // retained planes, which the layout addresses directly only with
          // direct static state.
          auto directDynamicStore = [&](sim::SimRefStoreOp store) {
            Value destination = store.getReference();
            auto target = writeAnalysis.lookup(destination);
            if (!writeAnalysis.hasDirectDynamicSelection(destination))
              return false;
            Type element =
                cast<sim::RefType>(destination.getType()).getElementType();
            if (!isa_and_nonnull<IntegerType, sim::LogicType>(
                    sim::getPackedScalarType(element)))
              return false;
            sim::EntryKind kind = current.getEntryKind();
            bool continuous = sim::has<sim::metadata::ContinuousStore>(store) ||
                              kind == sim::EntryKind::Continuous ||
                              kind == sim::EntryKind::PortInput ||
                              kind == sim::EntryKind::PortOutput;
            return certified(
                stateLayout->storage, target.descriptor,
                vpi.requiresPublicationGuards() && !hasLanguageOverride &&
                    (!vpi.allowsWrite() || !continuous || directStaticState));
          };
          // The driver and its resolved net have the same permission
          // across the entire group (IEEE 1800-2023 10.6.2).
          bool keepCheckpoint = !orderedOutput.empty() && current == function &&
                                orderedOutput.contains(*aotActorSlotFor(actor));
          auto runtimeNet = [&](Value value, uint64_t descriptor) {
            // A net read or drive needs the resolved net or contribution
            // address (IEEE 1800-2023 6.6.1). A helper's capture can name a
            // descriptor without being a constant handle in that function.
            const auto &proofs = writeAnalysis.getHandles().certificates;
            if (isa<sim::NetType>(value.getType())
                    ? !proofs.lookup(value).projected
                    : current != function &&
                          !value.getDefiningOp<sim::SimContextDriverOp>())
              return true;
            return keepCheckpoint ||
                   !certified(stateLayout->nets, descriptor, true);
          };
          auto runtimeNetValue = [&](Value net) {
            auto found = provenance.find(net);
            return found == provenance.end() || !found->second.descriptor ||
                   found->second.resource !=
                       schedule::ComputeResourceKind::Net ||
                   runtimeNet(net, *found->second.descriptor);
          };
          // A guarded variable still needs its force or assign mask, even
          // when its value feeds a direct net (IEEE 1800-2023 10.6).
          auto guardedStorage = [&](uint64_t descriptor) {
            if (!directNetsWithOverrides)
              return false;
            auto root =
                staticRoot(*stateLayout, schedule::ComputeResourceKind::Storage,
                           descriptor);
            return root && stateLayout->guardedHandles.contains(*root);
          };
          // `dynamicStore`, when given, is the blocking store to
          // `destination`, which may then keep a direct dynamic selection.
          auto runtimeStore = [&](Value destination,
                                  bool requireStaticAccess = true,
                                  bool requireStaticNBA = false,
                                  sim::SimRefStoreOp dynamicStore = {}) {
            if (locals.lookup(destination))
              return false;
            auto found = provenance.find(destination);
            if (found == provenance.end() || !found->second.descriptor ||
                (requireStaticAccess && found->second.dynamic &&
                 !(dynamicStore && directDynamicStore(dynamicStore))))
              return true;
            // LRM 9.4.2: blocking writes must preserve the executing actor's
            // identity when publishing to runtime waits. NBA staging does
            // not publish: the common ordered NBA barrier already delivers
            // those transitions after the actor returns (LRM 4.5, 10.4.2).
            // Driver provenance is normalized to its net descriptor;
            // include aliases whose resolved transition wakes a waiter.
            if (found->second.resource == schedule::ComputeResourceKind::Net)
              return runtimeObservedNets.contains(*found->second.descriptor) ||
                     runtimeNet(destination, *found->second.descriptor);
            if (guardedStorage(*found->second.descriptor))
              return true;
            const auto &handles = stateLayout->storage;
            auto handle = handles.find(*found->second.descriptor);
            talos_rt_stable_handle_v1 decoded{};
            Type element =
                cast<sim::RefType>(destination.getType()).getElementType();
            auto width = detail::nativeStateWidth(element);
            // LRM 4.6(a), 9.4.2: a bounded, non-suspending activation can
            // publish under its compiler-resolved actor identity. Shared
            // helpers without that identity still retain their checkpoint.
            // The publication only wakes the runtime waiter; the runtime must
            // also own the calendar so that waiter runs in this time slot
            // (4.5). A generated run-until loop could advance time first.
            bool ownedPublication = runtimeCalendar && current == function &&
                                    width &&
                                    (!found->second.dynamic || *width <= 64);
            if (handle == handles.end() ||
                !talos_rt_stable_handle_decode(handle->second, &decoded) ||
                decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC)
              return true;
            if (requireStaticNBA)
              return !stateLayout->nbaHandles.contains(decoded.id);
            return !ownedPublication &&
                   staticFanoutPlan.runtimeTransitionStates.contains(
                       decoded.id);
          };
          current.walk([&, &classification =
                               classification](Operation *operation) {
            // Record every operation that cannot run even in a process-free
            // checkpoint copy. A caller can avoid the entire block.
            auto checkpoint = [&] {
              classification->second.push_back(operation);
            };
            // NativeEvalSpecialization uses these predicates to select
            // inline output and to cut the path before a cold callback.
            // The callback returns a status but has no process (16.9.3).
            // Check every other operation even inside such a block.
            if (isa<sim::SimDisplayOp, sim::SimStringOutputFormatOp,
                    sim::SimStringScanFieldOp, sim::SimStopOp, sim::SimSpawnOp,
                    sim::SimDeferredEnqueueOp, sim::SimFinishOp,
                    sim::SimFatalOp, sim::SimClockedSampleReadOp,
                    sim::SimMonitorRegisterOp>(operation) &&
                (analysis::isDirectOutput(operation) ||
                 sim::isColdRuntimeCheckpoint(operation)))
              return;
            if (isa<sim::SimDPICallOp>(operation) &&
                (schedule::has<schedule::Field::EvalInlineWordImport>(
                     operation) ||
                 !hotFor(current).canExecute(operation)))
              return;
            // The descriptor epoch of a postponed display or a monitor is
            // read at the same checkpoint as its spawn (21.3.1).
            if (isa<sim::SimFileEpochOp>(operation) &&
                !hotFor(current).canExecute(operation) &&
                llvm::any_of(operation->getUsers(), [&](Operation *user) {
                  auto spawn = dyn_cast<sim::SimSpawnOp>(user);
                  return spawn &&
                         (sim::isPostponedDisplaySpawn(spawn) ||
                          sim::isMonitorSpawn(spawn)) &&
                         user->getBlock() == operation->getBlock();
                }))
              return;
            // A region kernel owns the wait outside its activation.
            if (!evalBody && current == actor &&
                sim::returnsToScheduler(operation))
              return;
            // A wide value may need a temporary plane through its last
            // use. Only a stack-sized buffer is independent of its users
            // after specialization (allocatePlaneBuffer).
            auto needsBuffer = [](Type type) {
              return isWideAggregate(type) && !fitsStackBuffer(llvm::divideCeil(
                                                  *nativeStateWidth(type), 8u));
            };
            if (llvm::any_of(operation->getResultTypes(), needsBuffer))
              return checkpoint();
            if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
              auto callee = planningSymbols.lookupSymbolIn<sim::SimFuncOp>(
                  metadataDesign, call.getCalleeAttr());
              if (!callee || callee.isExternal())
                return checkpoint();
              // The complete callee is checked below, including recursion.
              if (llvm::any_of(call.getResultTypes(), holdsManaged))
                checkpoint();
              return;
            }
            if (isInlineEvalOperation(operation)) {
              if (!sim::isInlineStringOperation(operation) &&
                  llvm::any_of(operation->getResultTypes(), holdsManaged))
                checkpoint();
              return;
            }
            if (isa_and_nonnull<arith::ArithDialect, cf::ControlFlowDialect,
                                math::MathDialect>(operation->getDialect()))
              return;
            // Dynamic stores without a direct-lowering certificate use
            // the bounded, override-aware runtime plane API. Preserve the
            // complete source activation at a checkpoint (IEEE
            // 1800-2023 4.6(a), 9.4.2, 11.5.1), including its transition
            // publications. Managed heap access uses the native actor's GC lane
            // and root scope. Keep that compiled activation at a runtime
            // service checkpoint; it is not a bytecode or coroutine
            // requirement. This also preserves notifications from managed field
            // stores.
            // Managed and guarded roots need a checkpoint even for a
            // reference to just one packed field.
            auto runtimeRootAccess = [&](Value reference) {
              if (locals.lookup(reference))
                return false;
              auto found = provenance.find(reference);
              if (found != provenance.end() && found->second.descriptor &&
                  found->second.resource ==
                      schedule::ComputeResourceKind::Storage)
                return managedRoots.contains(*found->second.descriptor) ||
                       guardedStorage(*found->second.descriptor) ||
                       !certified(stateLayout->storage,
                                  *found->second.descriptor, true);
              return true;
            };
            // A whole static string variable whose word, a slot of the state
            // planes that the collector scans, generated code may address in
            // place (planState). An eval access to it certifies it as direct.
            auto stringRoot = [&](Value reference) {
              if (!isa<sim::StringType>(
                      cast<sim::RefType>(reference.getType()).getElementType()))
                return std::optional<uint32_t>{};
              auto found = provenance.find(reference);
              if (found == provenance.end() || !found->second.descriptor ||
                  found->second.dynamic ||
                  found->second.resource !=
                      schedule::ComputeResourceKind::Storage ||
                  !stringRoots.contains(*found->second.descriptor))
                return std::optional<uint32_t>{};
              auto handle = stateLayout->storage.find(*found->second.descriptor);
              talos_rt_stable_handle_v1 decoded{};
              if (handle == stateLayout->storage.end() ||
                  !talos_rt_stable_handle_decode(handle->second, &decoded) ||
                  decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC ||
                  !directStringRoots.contains(decoded.id))
                return std::optional<uint32_t>{};
              stateLayout->directHandles.insert(decoded.id);
              return std::optional<uint32_t>{decoded.id};
            };
            // A store to one that no process, observer or dump waits on is a
            // plain store of the new word (no transition to publish).
            auto quietStringStore = [&](Value reference) {
              std::optional<uint32_t> root = stringRoot(reference);
              return root && stateLayout->transitionHandlesExact &&
                     !stateLayout->transitionHandles.contains(*root);
            };
            // A handle selection is arithmetic only with a known object
            // or a local allocation (11.5.1). Lowering checks the bound
            // again after resolving the actual handle.
            bool requiresRuntime;
            if (isa<sim::SimRefExtractOp, sim::SimRefSubelementOp,
                    sim::SimRefArrayElementOp, sim::SimRefDynExtractOp,
                    sim::SimNetExtractOp, sim::SimDriverExtractOp,
                    sim::SimDriverSubelementOp, sim::SimDriverArrayElementOp,
                    sim::SimDriverDynExtractOp, schedule::NativeWordViewOp>(
                    operation)) {
              Value input = operation->getOperand(0);
              if (locals.lookup(input))
                return;
              auto fact = provenance.lookup(input);
              if (!fact.descriptor)
                return checkpoint();
              auto &handles =
                  fact.resource == schedule::ComputeResourceKind::Net
                      ? stateLayout->nets
                      : stateLayout->storage;
              auto root = handles.find(*fact.descriptor);
              if (root == handles.end() || !nativeHandleObject(root->second))
                checkpoint();
              return;
            }
            if (auto allocation = dyn_cast<sim::SimRefAllocOp>(operation))
              requiresRuntime =
                  !locals.lookup(allocation.getResult()) ||
                  holdsManaged(cast<sim::RefType>(allocation.getType())
                                   .getElementType());
            else if (auto load = dyn_cast<sim::SimRefLoadOp>(operation))
              requiresRuntime = !stringRoot(load.getReference()) &&
                                runtimeRootAccess(load.getReference());
            else if (auto read = dyn_cast<sim::SimNetReadOp>(operation))
              requiresRuntime = holdsManaged(read.getResult().getType()) ||
                                runtimeNetValue(read.getNet());
            else if (auto read = dyn_cast<sim::SimDriverReadOp>(operation))
              requiresRuntime = holdsManaged(read.getResult().getType()) ||
                                runtimeNetValue(read.getDriver());
            else if (auto store = dyn_cast<sim::SimRefStoreOp>(operation))
              requiresRuntime = isa<sim::StringType>(store.getValue().getType())
                                    ? !quietStringStore(store.getReference()) ||
                                          runtimeStore(store.getReference())
                                    : runtimeRootAccess(store.getReference()) ||
                                          runtimeStore(store.getReference(),
                                                       true, false, store);
            else if (auto copy = dyn_cast<sim::SimRefCopyOp>(operation)) {
              Type type = cast<sim::RefType>(copy.getSource().getType())
                              .getElementType();
              auto width = nativeStateWidth(type);
              requiresRuntime =
                  !width || !fitsStackBuffer(llvm::divideCeil(*width, 8u)) ||
                  runtimeRootAccess(copy.getDestination()) ||
                  runtimeRootAccess(copy.getSource()) ||
                  runtimeStore(copy.getDestination());
            } else if (auto store = dyn_cast<sim::SimNetWriteOp>(operation))
              requiresRuntime = runtimeStore(store.getNet());
            else if (auto drive = dyn_cast<sim::SimDriverDriveOp>(operation))
              requiresRuntime = runtimeStore(drive.getDriver());
            // A fused kernel's drive publishes as the ordinary drive does.
            else if (auto drive =
                         dyn_cast<sim::SimDriverDriveChangedOp>(operation))
              requiresRuntime = runtimeStore(drive.getDriver());
            else if (auto enqueue = dyn_cast<sim::SimNBAEnqueueOp>(operation)) {
              // LRM 4.6(b), 10.4.2: roots excluded from static NBA
              // specialization (including delayed/immediate mixtures)
              // keep their complete owner at the ordered runtime queue. So
              // does a managed payload (a string or an object handle), which
              // that queue roots.
              requiresRuntime =
                  holdsManaged(enqueue.getValue().getType()) ||
                  (staticEvalIsland &&
                   runtimeStore(enqueue.getDestination(), false, true));
            }
            // A subroutine reference into a managed root reaches it too.
            else if (auto alias =
                         dyn_cast<sim::SimArgumentRefFromRefOp>(operation))
              requiresRuntime = runtimeRootAccess(alias.getInput());
            else
              return checkpoint();
            if (requiresRuntime)
              checkpoint();
          });
        }
        if (!classification->second.empty()) {
          needs.runtime = true;
          if (!needs.operation)
            needs.operation = classification->second.front();
          if (current != function)
            blockedHelpers.push_back(current);
        }
        // A service in a callee on a cold path has the same requirements.
        current.walk([&](sim::SimCallOp call) {
          if (sim::SimFuncOp callee =
                  planningSymbols.lookupSymbolIn<sim::SimFuncOp>(
                      metadataDesign, call.getCalleeAttr())) {
            pending.push_back(callee);
            callers[callee].push_back(call);
          }
        });
      }
      needs.runtime |= needs.rejected;
      if (needs.runtime && evalBody && !needs.rejected && !needs.observedEnd &&
          !aotEligibility.getRuntimeCheckpointActors().contains(actor) &&
          !orderedOutput.contains(*aotActorSlotFor(actor)) &&
          !schedule::has<schedule::Field::EvalCheckpointOnly>(function)) {
        Blockers cuts = runtimeBodies.lookup(function);
        // Keep shared definitions intact. Walk back from unproved helpers
        // to this activation's call sites, also through recursive calls.
        DenseSet<Operation *> seen;
        while (!blockedHelpers.empty()) {
          Operation *fn = blockedHelpers.pop_back_val();
          if (!seen.insert(fn).second)
            continue;
          for (auto call : callers[fn]) {
            auto caller = call->getParentOfType<sim::SimFuncOp>();
            if (caller == function)
              cuts.push_back(call);
            else
              blockedHelpers.push_back(caller);
          }
        }
        // Only an activation entered exclusively through its dispatcher
        // can rely on the probe. A direct call would bypass it.
        if (!calledFunctions) {
          calledFunctions.emplace();
          metadataDesign.walk([&](sim::SimCallOp call) {
            calledFunctions->insert(call.getCalleeAttr().getAttr());
          });
        }
        bool guardIdle =
            schedule::has<schedule::Field::InitialLiveSlot>(actor) ||
            (runtimeCalendar && !vpi.allowsRead() &&
             native::has<native::ClosedExecutable>(module));
        if (!cuts.empty() &&
            !calledFunctions->contains(function.getSymNameAttr()))
          needs.cuts = findProcessCuts(actor, function, cuts, guardIdle);
      }
      return needs;
    };
    // Admit `function`, which runs an activation of `actor`. Returns whether
    // it needs the runtime, which then runs it at a checkpoint.
    auto admitBody = [&](sim::SimFuncOp actor, sim::SimFuncOp function) {
      bool evalBody = function != actor;
      if (inlineWordImports && evalBody)
        markInlineWordImports(function);
      ActivationNeeds needs = classifyActivation(actor, function);
      if (!needs.cuts.empty()) {
        cutProcessPaths(function, needs.cuts);
        runtimeBodies.erase(function);
        return false;
      }
      if (needs.runtime) {
        // With no periodic clock, a coordinator that can only dispatch
        // checkpoints sends every activation straight back to the runtime.
        checkDirectWork |= needs.rejected || periodicClocks.empty();
        if (evalBody)
          ::talos::schedule::set<::talos::schedule::Field::EvalCheckpointOnly>(
              function, UnitAttr::get(module.getContext()));
        // planActors already reported actors that have no direct entry.
        if (reportFallbacks &&
            !aotEligibility.getRuntimeCheckpointActors().contains(actor)) {
          // List every runtime-requiring operation, not only the first: one
          // is enough to demote the body, so each one is a blocker.
          SmallVector<Operation *> blockers;
          for (sim::SimFuncOp reached : needs.closure) {
            auto &cache = reached == function ? runtimeBodies : runtimeHelpers;
            llvm::append_range(blockers, cache.find(reached)->second);
          }
          if (needs.observedEnd)
            native::reportFallback(module,
                                   {"checkpoint", "process-end-observed",
                                    actor.getSymName(), actor.getLoc(),
                                    std::nullopt, function.getSymName().str()});
          else if (blockers.empty())
            native::reportFallback(
                module, {"checkpoint", "runtime-state-access",
                         actor.getSymName(), actor.getLoc(), std::nullopt,
                         function.getSymName().str()});
          for (Operation *blocker : blockers)
            native::reportFallback(
                module,
                {"checkpoint", "runtime-state-access", actor.getSymName(),
                 actor.getLoc(), blocker->getLoc(),
                 blocker->getName().getStringRef().str()});
        }
        if (detailedTiming) {
          llvm::errs() << "talos eval checkpoint admission: actor="
                       << *aotActorSlotFor(actor)
                       << " function=" << actor.getSymName()
                       << " body=" << function.getSymName() << " reason="
                       << (needs.observedEnd ? "process-end-observed"
                                             : "runtime-state-access");
          if (needs.operation)
            llvm::errs() << " operation=" << needs.operation->getName()
                         << " source=" << needs.operation->getLoc();
          llvm::errs() << '\n';
        }
      }
      return needs.runtime;
    };
    auto lookupBody = [&](FlatSymbolRefAttr body) {
      return body ? planningSymbols.lookupSymbolIn<sim::SimFuncOp>(
                        metadataDesign, body)
                  : sim::SimFuncOp{};
    };
    // A generated region kernel without an eval body is its own direct
    // activation (materializeDirectFragments).
    auto runsOwnBody = [&](sim::SimFuncOp actor) {
      return ::talos::schedule::has<schedule::metadata::nativeRegionBody>(
                 actor) &&
             ::talos::schedule::has<
                 schedule::metadata::evalReconstructsContinuationArgs>(actor);
    };
    // Whether an admitted process has to run in the runtime as a whole. A body
    // of which only some paths do hands over just those, and a process without
    // a generated body is not part of the loop.
    auto runsInRuntime = [&](sim::SimFuncOp actor) {
      if (aotEligibility.getRuntimeCheckpointActors().contains(actor))
        return true;
      SmallVector<sim::SimFuncOp> functions;
      if (auto body = schedule::get<schedule::Field::EvalBody>(actor))
        functions.push_back(lookupBody(body));
      if (auto handoffs =
              schedule::get<schedule::Field::EvalHandoffBodies>(actor))
        for (Attribute handoff : handoffs)
          functions.push_back(lookupBody(cast<FlatSymbolRefAttr>(handoff)));
      if (functions.empty() && runsOwnBody(actor))
        functions.push_back(actor);
      return llvm::any_of(functions, [&](sim::SimFuncOp function) {
        if (!function ||
            schedule::has<schedule::Field::EvalCheckpointOnly>(function))
          return true;
        ActivationNeeds needs = classifyActivation(actor, function);
        return needs.runtime && needs.cuts.empty();
      });
    };
    // With a computed delay or an event-triggered watch the loop is exclusive
    // so far. It ends whenever a process needs the runtime, which costs far
    // more than sharing if it happens at the edges of a clock. So share it if
    // an admitted process runs in the runtime, unless its waits provably do
    // not follow a clock. A deadline still ends in a time slot of its own
    // (IEEE 1800-2023 4.5, 9.4.1).
    if (!runtimeCalendar && !periodicClocks.empty() && cleanSuperstep &&
        staticFanoutPlan.exact &&
        (hasComputedDelay || (canShare && staticEvalIsland))) {
      DenseSet<uint32_t> clockSlots;
      for (auto clock : periodicClocks)
        clockSlots.insert(clock.getActorSlot());
      std::optional<analysis::WaiterLoadAnalysis> loads;
      for (auto actor : metadataDesign.getOps<sim::SimFuncOp>()) {
        std::optional<uint32_t> slot = aotActorSlotFor(actor);
        if (slot && clockSlots.contains(*slot))
          continue;
        // The runtime also takes over an edge at which such a deadline falls.
        staticFanoutPlan.runtimeAtEdges |=
            actor
                .walk([&](sim::SimSuspendDelayOp delay) {
                  bool once = actor.getEntryKind() == sim::EntryKind::Initial &&
                              analysis::classifyInitialBootstrapWait(delay) ==
                                  analysis::InitialBootstrap::Once;
                  return once ? WalkResult::advance() : WalkResult::interrupt();
                })
                .wasInterrupted();
        if (!slot || !runsInRuntime(actor))
          continue;
        if (!loads)
          loads.emplace(metadataDesign);
        if (!loads->mayFollowClock(actor))
          continue;
        if (canShare) {
          staticEvalIsland = runtimeCalendar = true;
          staticFanoutPlan.runtimeAtEdges = false;
          runtimeBodies.clear();
          runtimeHelpers.clear();
          hotPaths.clear();
        } else {
          staticFanoutPlan.runtimeAtEdges = true;
        }
        break;
      }
    }
    if (detailedTiming)
      llvm::errs() << "talos eval runtime-calendar eligibility: island="
                   << staticEvalIsland << " exact=" << staticFanoutPlan.exact
                   << " observers=" << hasObserver
                   << " inactive-delay=" << hasInactiveDelay
                   << " dpi-exports=" << callableExports
                   << " constant-query-exports=" << constantDPIQueryExports
                   << " coverage=" << coverage
                   << " eligible=" << runtimeCalendar << '\n';
    inlineWordImports =
        runtimeCalendar && !vpi.allowsRead() && !callableExports &&
        native::has<native::ClosedExecutable>(module) &&
        !metadataDesign
             .walk([](Operation *op) {
               return analysis::mayRunForeignDesignCode(op,
                                                        /*contextOnly=*/true)
                          ? WalkResult::interrupt()
                          : WalkResult::advance();
             })
             .wasInterrupted();
    auto admitActor = [&](sim::SimFuncOp actor) -> LogicalResult {
      if (!aotActorSlotFor(actor))
        return success();
      auto body =
          ::talos::schedule::get<::talos::schedule::Field::EvalBody>(actor);
      if (sim::SimFuncOp function = lookupBody(body))
        if (!admitBody(actor, function) &&
            !schedule::has<schedule::Field::EvalCheckpointOnly>(function) &&
            !aotEligibility.getRuntimeCheckpointActors().contains(actor))
          directCandidates.push_back(function);
      auto handoffs =
          ::talos::schedule::get<::talos::schedule::Field::EvalHandoffBodies>(
              actor);
      if (handoffs)
        for (Attribute handoff : handoffs)
          if (sim::SimFuncOp function =
                  lookupBody(cast<FlatSymbolRefAttr>(handoff)))
            (void)admitBody(actor, function);
      // A region kernel whose activation needs the runtime, such as a drive of
      // a net that a runtime waiter observes (runtimeStore), runs every
      // continuation at an exact runtime checkpoint, as an eval body that needs
      // it does.
      if (body || handoffs || !runsOwnBody(actor))
        return success();
      if (!admitBody(actor, actor)) {
        directCandidates.push_back(actor);
        return success();
      }
      IntegerAttr codeUnit = actor.getCodeUnitIdAttr();
      auto analyzed = analyses.find(actor.getOperation());
      if (!codeUnit || analyzed == analyses.end())
        return actor.emitOpError(
            "runtime-observed region kernel has no process analysis");
      if (runtime::has<runtime::BytecodeImage>(module) &&
          !runtime::has<runtime::BytecodeFunction>(actor))
        return actor.emitOpError(
            "runtime checkpoint requires retained bytecode");
      for (const ProcessSuspension &suspension :
           analyzed->second->getSuspensions())
        runtimeCheckpointContinuations.insert(
            {codeUnit.getUInt(), suspension.continuationID});
      checkpointOnlyActors.insert(codeUnit.getUInt());
      return success();
    };
    for (sim::SimFuncOp actor :
         analysis::collectInWalkOrder<sim::SimFuncOp>(metadataDesign))
      if (failed(admitActor(actor)))
        return failure();
    // An admitted eval access certified its string roots as direct
    // (stringRoot); their lowering needs direct state as well.
    directStaticState |= staticSpecialization && vpi.hasComputeGraph() &&
                         !hasDynamicLanguageOverride &&
                         !stateLayout->directHandles.empty();
    if (runtimeCalendar)
      ::talos::schedule::set<::talos::schedule::Field::EvalRuntimeCalendar>(
          module, UnitAttr::get(module.getContext()));
    if (runtimeCalendar && hasObserver) {
      // The certificate describes HDL writers. The runtime separates the
      // publication image before a VPI mutation (38.34, lrm-2023.txt:73552)
      // or when a live read lease is acquired (38.36, lrm-2023.txt:73967).
      bool hasSAIF = saif::has<saif::Output>(module);
      LateInputWrite late;
      bool shared = !hasSAIF && publishesAssertionInputsInOrder(
                                    metadataDesign, assertionInputs,
                                    *stateLayout, provenanceAnalysis, late);
      schedule::set<schedule::Field::EvalAssertionObservers>(
          module, BoolAttr::get(module.getContext(), shared));
      size_t roots =
          assertionInputs.storage.size() + assertionInputs.nets.size();
      // A fused kernel has the name and the place of one of its processes, but
      // each operation keeps its own place.
      if (!shared && !hasSAIF && roots) {
        bool fused =
            late.writer &&
            schedule::has<schedule::Field::EvalFusionGroup>(late.writer);
        std::optional<Location> location;
        if (late.op)
          location = late.op->getLoc();
        else if (late.writer && !fused)
          location = late.writer.getLoc();
        sim::reportProcessFallback(
            module, "state-image-separate",
            late.writer ? "assertion-input-writer" : "assertion-input-unproven",
            fused ? sim::SimFuncOp{} : late.writer, location, {});
      }
      if (detailedTiming)
        llvm::errs() << "talos eval assertion inputs: roots=" << roots
                     << " forwarded=" << shared << '\n';
    }
  }
  if (schedule::has<schedule::Field::ForceGenericNBA>(module) &&
      schedule::has<schedule::Field::EvalRuntimeCalendar>(module)) {
    // Reuse the source writer proof without installing accumulators or static
    // sites. The ordinary queue checks its pending writes at each capture.
    ScopedDiagnosticHandler optionalProof(
        module.getContext(), [](Diagnostic &) { return success(); });
    auto writes =
        buildNativeStaticNBAPlan(module, *stateLayout, staticNBACommits, true);
    if (succeeded(writes)) {
      for (auto [root, inert] :
           llvm::zip_equal(writes->roots, writes->unchangedSafeRoots))
        if (inert)
          stateLayout->genericNBAHoldRoots.insert(root.static_state);
      for (auto [site, offset] : writes->siteFixedOffsets) {
        uint32_t root = writes->siteRoots.at(site);
        uint64_t width = writes->unchangedSafeRoots[root]
                             ? writes->roots[root].bit_width - offset
                             : writes->unchangedSiteWidths.lookup(site);
        if (width && offset <= INT32_MAX)
          stateLayout->genericNBAHoldTargets.try_emplace(
              site, NativeStateLayout::NBAHoldTarget{
                        talos_rt_stable_handle_encode(
                            TALOS_RT_STABLE_HANDLE_STATIC,
                            writes->roots[root].static_state, int64_t(offset)),
                        width});
      }
    }
  }
  // With inexact fanout partial Auto falls back to the runtime queue below.
  // The only part of the static NBA plan that could survive that fallback
  // is direct access to accumulator roots. If all have it already, there is
  // no need to analyze even the kernel's startup-only enqueues.
  if (staticNBA && nativeScheduler == schedule::NativeSchedulerMode::Auto &&
      !aotEligibility.isFullyEligible() && !staticFanoutPlan.exact &&
      directStaticState &&
      llvm::all_of(stateLayout->nbaHandles, [&](uint32_t id) {
        return stateLayout->directHandles.contains(id);
      }))
    staticNBA = false;
  if (staticNBA) {
    FailureOr<NativeStaticNBAPlan> plan =
        buildNativeStaticNBAPlan(module, *stateLayout, staticNBACommits, true);
    if (failed(plan))
      return failure();
    staticNBAPlan = std::move(*plan);
    // IEEE 1800-2023 4.4.2.4, 4.5, 4.6(b), 10.4.2: a runtime calendar
    // shares the NBA barrier with generated Active work. Preserve execution
    // order whenever intermediate updates are observable (9.4.2).
    // Merge-safe roots use compiler-owned accumulators or fixed clocked
    // slots visible to that barrier. Width alone does not require scheduling
    // an event. Observable update sequences retain their ordering boundary.
    staticNBA = !staticNBAPlan.roots.empty();
    // The generated queue orders all executions of its certified NBA sites,
    // splitting wide payloads into records. Before packed lowering, retain a
    // runtime owner if another site on its root has no admitted Eval body or
    // a payload cannot be queued. A late Eval decline cannot restore the
    // original per-update runtime publications.
    SmallVector<llvm::SmallDenseSet<uint64_t, 4>> generatedOrigins(
        staticNBAPlan.roots.size());
    SmallVector<uint8_t> queuePayloadSupported(staticNBAPlan.roots.size(), 1);
    auto semanticOrigin = [&](uint64_t site) {
      auto origin = staticNBAPlan.siteSemanticOrigins.find(site);
      return origin == staticNBAPlan.siteSemanticOrigins.end() ? site
                                                               : origin->second;
    };
    // LRM 4.6(b), 10.4.2: a startup NBA executes before the coordinator first
    // runs and the runtime barrier commits it before the coordinator commits
    // its queue, in execution order. The shared calendar instead queues it
    // beside generated records (runtimeQueueRoots below).
    bool sharedCalendar =
        ::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
            module);
    auto startupClosed = [&](uint64_t site) {
      return !sharedCalendar &&
             staticNBAPlan.startupOrigins.contains(semanticOrigin(site));
    };
    SmallVector<sim::SimFuncOp> admittedBodies;
    SmallVector<bool> clockedBodies;
    llvm::SmallPtrSet<Operation *, 8> mixedTierBodies;
    llvm::SmallPtrSet<Operation *, 8> checkpointSources;
    // Fanout entries by actor slot and layout bounds by handle, so each actor
    // visits only its own entries.
    DenseMap<uint32_t, SmallVector<const talos_rt_static_fanout_entry *>>
        entriesBySlot;
    for (const talos_rt_static_fanout_entry &entry : staticFanoutPlan.entries)
      entriesBySlot[entry.actor_slot].push_back(&entry);
    DenseMap<uint64_t, uint64_t> boundOffsets;
    for (const auto &bound : stateLayout->bounds)
      boundOffsets.try_emplace(bound.handleID, bound.offset);
    if (metadataDesign)
      sim::forEachDesignOp(metadataDesign, [&](sim::SimFuncOp actor) {
        std::optional<uint32_t> slot = aotActorSlotFor(actor);
        if (!slot)
          return;
        auto body =
            ::talos::schedule::get<::talos::schedule::Field::EvalBody>(actor);
        if (body)
          if (sim::SimFuncOp function =
                  planningSymbols.lookupSymbolIn<sim::SimFuncOp>(metadataDesign,
                                                                 body)) {
            admittedBodies.push_back(function);
            unsigned suspensions = 0;
            bool edgeActivation = false;
            actor.walk([&](Operation *operation) {
              if (!sim::isSuspensionOp(operation))
                return;
              ++suspensions;
              edgeActivation |= isa<sim::SimSuspendEdgeOp>(operation);
            });
            bool periodicIngress = false;
            bool nonPeriodicIngress = false;
            for (const talos_rt_static_fanout_entry *entry :
                 entriesBySlot.lookup(*slot)) {
              auto offset = boundOffsets.find(entry->static_state);
              bool periodic =
                  offset != boundOffsets.end() && entry->bit_width == 1 &&
                  stateLayout->hasClockTickBound(
                      entry->static_state, offset->second + entry->low_bit);
              periodicIngress |= periodic;
              nonPeriodicIngress |= !periodic;
            }
            clockedBodies.push_back(suspensions == 1 && edgeActivation &&
                                    periodicIngress && !nonPeriodicIngress);
            auto bytecode = aotEligibility.getBytecodeFragments().find(
                actor.getOperation());
            if (bytecode != aotEligibility.getBytecodeFragments().end() &&
                !bytecode->second.empty())
              mixedTierBodies.insert(function.getOperation());
            else if (discardable::has<schedule::ProcessCheckpoint>(function))
              checkpointSources.insert(actor.getOperation());
          }
      });
    SmallVector<llvm::SmallDenseSet<uint32_t, 4>> bodyWideRoots(
        admittedBodies.size());
    SmallVector<bool> bodyNeedsOrderedNBA(admittedBodies.size(), false);
    SmallVector<bool> bodyUsesOrderedQueue(admittedBodies.size(), false);
    for (auto [index, function] : llvm::enumerate(admittedBodies)) {
      SmallVector<sim::SimFuncOp> pending{function};
      llvm::SmallPtrSet<Operation *, 8> visited;
      while (!pending.empty()) {
        sim::SimFuncOp current = pending.pop_back_val();
        if (!visited.insert(current.getOperation()).second)
          continue;
        current.walk([&, &index = index,
                      &function = function](sim::SimNBAEnqueueOp enqueue) {
          schedule::NBASiteAttr site = enqueue.getSiteAttr();
          auto root = site ? staticNBAPlan.siteRoots.find(site.getId())
                           : staticNBAPlan.siteRoots.end();
          if (root == staticNBAPlan.siteRoots.end() ||
              root->second >= generatedOrigins.size())
            return;
          // The generated accumulator publishes one old-to-final transition.
          // An activation with observable intermediate writes needs a closed
          // ordered queue or a runtime checkpoint throughout. Change-only roots
          // (including converted change waits) cannot observe cross-root commit
          // order, so they require per-root closure rather than global order.
          bool perRootOnly = staticNBAPlan.changeWatchedRoots[root->second] ||
                             staticNBAPlan.perRootOrderedRoots[root->second];
          bodyNeedsOrderedNBA[index] |=
              !staticNBAPlan.mergeSafeRoots[root->second] && !perRootOnly;
          bodyUsesOrderedQueue[index] |=
              !staticNBAPlan.mergeSafeRoots[root->second];
          if (staticNBAPlan.roots[root->second].bit_width > 64 ||
              staticNBAPlan.perRootOrderedRoots[root->second])
            bodyWideRoots[index].insert(root->second);
          if (current == function) {
            generatedOrigins[root->second].insert(semanticOrigin(site.getId()));
            if (mixedTierBodies.contains(function.getOperation()))
              queuePayloadSupported[root->second] = 0;
          } else
            // Shared helpers have no single generated owner. The LLVM
            // preflight also declines them, so decide before packed lowering.
            queuePayloadSupported[root->second] = 0;
        });
        if (metadataDesign)
          current.walk([&](sim::SimCallOp call) {
            if (sim::SimFuncOp callee =
                    planningSymbols.lookupSymbolIn<sim::SimFuncOp>(
                        metadataDesign, call.getCalleeAttr()))
              pending.push_back(callee);
          });
      }
    }
    // A queue record carries a dynamic bit offset and a fixed payload width.
    // A packed selection needs no clipping mask when its complete payload
    // fits its immediate parent view. Prove this before assigning ownership;
    // packed lowering independently rechecks it on the final function CFG
    // (IEEE 1800-2023 11.5.1). The queue still captures each target and value
    // at enqueue and commits repeated sites in execution order (4.9.4, 4.6(b)).
    DenseMap<Operation *, std::unique_ptr<analysis::NativeWordRangeAnalysis>>
        sliceRanges;
    auto fixedReference = [](Value destination) {
      while (destination) {
        if (destination.getDefiningOp<sim::SimContextStorageOp>())
          return true;
        if (auto argument = dyn_cast<BlockArgument>(destination)) {
          auto function =
              dyn_cast<sim::SimFuncOp>(argument.getOwner()->getParentOp());
          return function && argument.getOwner()->isEntryBlock();
        }
        if (auto element =
                destination.getDefiningOp<sim::SimRefArrayElementOp>()) {
          destination = element.getInput();
          continue;
        }
        if (auto extract = destination.getDefiningOp<sim::SimRefExtractOp>()) {
          destination = extract.getInput();
          continue;
        }
        if (auto subelement =
                destination.getDefiningOp<sim::SimRefSubelementOp>()) {
          destination = subelement.getInput();
          continue;
        }
        return false;
      }
      return false;
    };
    module.walk([&](sim::SimNBAEnqueueOp enqueue) {
      schedule::NBASiteAttr site = enqueue.getSiteAttr();
      auto root = site ? staticNBAPlan.siteRoots.find(site.getId())
                       : staticNBAPlan.siteRoots.end();
      if (root == staticNBAPlan.siteRoots.end() ||
          root->second >= queuePayloadSupported.size() ||
          startupClosed(site.getId()))
        return;
      auto width = detail::nativeStateWidth(enqueue.getValue().getType());
      // Queue staging splits the enclosing block, which a structured
      // single-block region such as scf.for cannot hold. The queue drains at
      // the NBA barrier only; a reactive-set writer commits in Re-NBA, which
      // stays runtime scheduled. Both must be decided here, since a later
      // Eval decline cannot restore the per-update runtime publications. A
      // payload wider than one record is staged as consecutive 64-bit chunks
      // within the bounds of the chunk-site encoding (evalNBAChunkSite).
      auto function = enqueue->getParentOfType<sim::SimFuncOp>();
      Value target = enqueue.getDestination();
      bool completeSlice = true;
      if (auto view = target.getDefiningOp<sim::SimRefDynExtractOp>()) {
        completeSlice = false;
        if (function) {
          auto &ranges = sliceRanges[function];
          if (!ranges)
            ranges =
                std::make_unique<analysis::NativeWordRangeAnalysis>(function);
          if (!ranges->isReachable(enqueue))
            return;
          completeSlice = ranges->containsPackedSlice(view);
        }
        target = view.getInput();
      }
      if (!width || *width == 0 ||
          (*width > 64 && (site.getId() >= (uint64_t{1} << 48) ||
                           (*width + 63) / 64 >= (uint64_t{1} << 15))) ||
          enqueue.getDelay() || site.getTiming() || !function ||
          function.getHomeRegion() != sim::EventRegion::Active ||
          enqueue->getParentRegion() != &function.getBody() || !completeSlice ||
          (!staticNBAPlan.independentSiteWrites[root->second] &&
           !fixedReference(target)))
        queuePayloadSupported[root->second] = 0;
    });
    SmallVector<uint8_t> orderedRootClosed(staticNBAPlan.roots.size(), 1);
    for (const talos_rt_static_nba_site &site : staticNBAPlan.sites)
      if (site.root < orderedRootClosed.size() &&
          !generatedOrigins[site.root].contains(semanticOrigin(site.site)) &&
          !startupClosed(site.site))
        orderedRootClosed[site.root] = 0;
    // LRM 4.6(b), 10.4.2: the common calendar can preserve source execution
    // order across runtime and generated owners by sharing the actual queue.
    // Include initializer writes rather than mistaking them for asynchronous
    // clock writers or requiring a checkpoint on every later clock edge.
    staticNBAPlan.runtimeQueueRoots.assign(staticNBAPlan.roots.size(), 0);
    if (::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
            module))
      for (uint32_t root = 0; root != orderedRootClosed.size(); ++root)
        if (queuePayloadSupported[root]) {
          staticNBAPlan.runtimeQueueRoots[root] = 1;
          orderedRootClosed[root] = 1;
        }
    // A path probe sends the entire activation to its source process
    // before it makes any assignments. A variable written only on such
    // paths has no generated captures to interleave with its runtime ones.
    // Where the order across variables is observable, UpdateOrder takes
    // over earlier generated captures before the runtime queues its own
    // (4.6(b), 10.4.2). Keep the closure check for every other writer,
    // including another site on the same root in the generated body.
    auto checkpointWrite = [&](sim::SimNBAEnqueueOp enqueue, uint32_t root) {
      return !sharedCalendar && staticNBAPlan.generatedBesideOrderedQueue &&
             generatedOrigins[root].empty() &&
             checkpointSources.contains(
                 enqueue->getParentOfType<sim::SimFuncOp>());
    };
    if (detailedTiming)
      module.walk([&](sim::SimNBAEnqueueOp enqueue) {
        auto site = enqueue.getSiteAttr();
        auto root = site ? staticNBAPlan.siteRoots.find(site.getId())
                         : staticNBAPlan.siteRoots.end();
        if (root == staticNBAPlan.siteRoots.end() ||
            orderedRootClosed[root->second] ||
            checkpointWrite(enqueue, root->second) ||
            generatedOrigins[root->second].contains(
                semanticOrigin(site.getId())))
          return;
        // LRM 4.6(b), 10.4.2: name the physical origin whose writes would
        // otherwise interleave with the generated ordered batch.
        llvm::errs() << "talos NBA missing generated origin: root="
                     << root->second << " site=" << site.getId()
                     << " origin=" << semanticOrigin(site.getId())
                     << " function="
                     << enqueue->getParentOfType<sim::SimFuncOp>().getSymName()
                     << " source=" << enqueue.getLoc() << '\n';
      });
    if (detailedTiming && !sharedCalendar &&
        !staticNBAPlan.startupOrigins.empty()) {
      llvm::SmallDenseSet<uint32_t, 8> startupRoots;
      for (const talos_rt_static_nba_site &site : staticNBAPlan.sites)
        if (startupClosed(site.site))
          startupRoots.insert(site.root);
      llvm::errs() << "talos NBA startup origins: origins="
                   << staticNBAPlan.startupOrigins.size()
                   << " roots=" << startupRoots.size() << '\n';
    }
    // Every observable update must keep its place (4.6(b), 10.4.2).
    // A merge-safe root keeps its accumulator and cannot reveal that order.
    bool everySiteOrdered = true;
    module.walk([&](sim::SimNBAEnqueueOp enqueue) {
      schedule::NBASiteAttr site = enqueue.getSiteAttr();
      auto root = site ? staticNBAPlan.siteRoots.find(site.getId())
                       : staticNBAPlan.siteRoots.end();
      if (root != staticNBAPlan.siteRoots.end() &&
          root->second < staticNBAPlan.mergeSafeRoots.size() &&
          (staticNBAPlan.mergeSafeRoots[root->second] ||
           staticNBAPlan.changeWatchedRoots[root->second] ||
           staticNBAPlan.perRootOrderedRoots[root->second]))
        return;
      bool supported = root != staticNBAPlan.siteRoots.end() &&
                       root->second < orderedRootClosed.size() &&
                       queuePayloadSupported[root->second] &&
                       (orderedRootClosed[root->second] ||
                        checkpointWrite(enqueue, root->second));
      if (!supported && detailedTiming) {
        auto function = enqueue->getParentOfType<sim::SimFuncOp>();
        llvm::errs() << "ordered NBA boundary: function="
                     << (function ? function.getSymName() : StringRef("?"))
                     << " site=" << (site ? site.getId() : UINT64_MAX)
                     << " root="
                     << (root == staticNBAPlan.siteRoots.end() ? UINT32_MAX
                                                               : root->second)
                     << '\n';
      }
      everySiteOrdered &= supported;
    });
    // Wide roots have no scalar accumulator. Even merge-safe roots need a
    // closed queue here; a runtime initializer can otherwise escape the NBA
    // ownership proof. Moving one owner to a checkpoint also opens its other
    // roots, so propagate the boundary before lowering any publications
    // (IEEE 1800-2023 4.6(b), 10.4.2).
    DenseMap<uint32_t, SmallVector<unsigned>> ownersByRoot;
    SmallVector<unsigned> ownerWorklist;
    DenseSet<unsigned> ownerQueued, processedRuntimeOwners;
    auto enqueueOwner = [&](unsigned index) {
      if (ownerQueued.insert(index).second)
        ownerWorklist.push_back(index);
    };
    for (auto [index, roots] : llvm::enumerate(bodyWideRoots)) {
      for (uint32_t root : roots)
        ownersByRoot[root].push_back(index);
      enqueueOwner(index);
    }
    while (!ownerWorklist.empty()) {
      unsigned index = ownerWorklist.pop_back_val();
      ownerQueued.erase(index);
      sim::SimFuncOp function = admittedBodies[index];
      if (processedRuntimeOwners.contains(index))
        continue;
      bool runtimeOwner =
          ::talos::schedule::has<evalRuntimeNBARequiredAttr>(function) ||
          ::talos::schedule::has<::talos::schedule::Field::EvalCheckpointOnly>(
              function) ||
          (bodyNeedsOrderedNBA[index] && !everySiteOrdered) ||
          llvm::any_of(bodyWideRoots[index], [&](uint32_t root) {
            return !orderedRootClosed[root] || !queuePayloadSupported[root];
          });
      if (!runtimeOwner)
        continue;
      if (detailedTiming &&
          !::talos::schedule::has<evalRuntimeNBARequiredAttr>(function)) {
        llvm::errs() << "talos eval checkpoint admission: body="
                     << function.getSymName()
                     << " reason=runtime-nba-owner ordered="
                     << bodyNeedsOrderedNBA[index]
                     << " global-queue-closed=" << everySiteOrdered
                     << " clocked=" << clockedBodies[index] << " wide-roots=";
        for (uint32_t root : bodyWideRoots[index])
          llvm::errs() << root << ":" << staticNBAPlan.roots[root].bit_width
                       << ":" << static_cast<bool>(orderedRootClosed[root])
                       << ":" << static_cast<bool>(queuePayloadSupported[root])
                       << ":merge="
                       << static_cast<bool>(staticNBAPlan.mergeSafeRoots[root])
                       << ":independent="
                       << static_cast<bool>(
                              staticNBAPlan.independentSiteWrites[root])
                       << ",";
        llvm::errs() << '\n';
      }
      // An owner already at a checkpoint adds no new blocker of its own.
      if (!schedule::has<evalRuntimeNBARequiredAttr>(function) &&
          !schedule::has<schedule::Field::EvalCheckpointOnly>(function)) {
        std::string cause;
        if (bodyNeedsOrderedNBA[index] && !everySiteOrdered)
          cause = "ordered-nba-queue-open";
        else
          for (uint32_t root : bodyWideRoots[index])
            if (!orderedRootClosed[root] || !queuePayloadSupported[root]) {
              cause = ("wide-root=" + Twine(root) + ":" +
                       Twine(staticNBAPlan.roots[root].bit_width))
                          .str();
              break;
            }
        native::reportFallback(module,
                               {"checkpoint", "runtime-nba-owner",
                                function.getSymName(), function.getLoc(),
                                std::nullopt, "cause=" + cause});
      }
      ::talos::schedule::set<evalRuntimeNBARequiredAttr>(
          function, UnitAttr::get(module.getContext()));
      processedRuntimeOwners.insert(index);
      if (bodyNeedsOrderedNBA[index] && everySiteOrdered) {
        everySiteOrdered = false;
        for (unsigned dependent = 0; dependent != admittedBodies.size();
             ++dependent)
          if (bodyNeedsOrderedNBA[dependent])
            enqueueOwner(dependent);
      }
      for (uint32_t root : bodyWideRoots[index])
        if (orderedRootClosed[root] && !staticNBAPlan.runtimeQueueRoots[root]) {
          orderedRootClosed[root] = 0;
          for (unsigned dependent : ownersByRoot.lookup(root))
            enqueueOwner(dependent);
        }
    }
    for (auto [index, function] : llvm::enumerate(admittedBodies))
      if (bodyUsesOrderedQueue[index] &&
          !::talos::schedule::has<evalRuntimeNBARequiredAttr>(function))
        ::talos::schedule::set<::talos::schedule::Field::EvalOrderedNbaQueue>(
            function, UnitAttr::get(module.getContext()));
    materializeNBAAccumulators = true;
    directStaticState |=
        llvm::any_of(staticNBAPlan.generatedAccumulators,
                     [](const std::string &name) { return !name.empty(); });
    for (auto [root, accumulator] : llvm::zip_equal(
             staticNBAPlan.roots, staticNBAPlan.generatedAccumulators))
      if (!accumulator.empty())
        stateLayout->directHandles.insert(root.static_state);
  }
  if (useAOT) {
    for (auto &entry : analyses) {
      auto function = dyn_cast_if_present<sim::SimFuncOp>(entry.first);
      if (!function)
        return failure();
      auto bytecode = aotEligibility.getBytecodeFragments().find(entry.first);
      if (bytecode == aotEligibility.getBytecodeFragments().end())
        continue;
      SmallPtrSet<Block *, 8> bytecodeBlocks(bytecode->second.begin(),
                                             bytecode->second.end());
      auto activationRequiresBytecode = [&](Block *start) {
        SmallVector<Block *> pending{start};
        SmallPtrSet<Block *, 16> visited;
        while (!pending.empty()) {
          Block *block = pending.pop_back_val();
          if (!visited.insert(block).second)
            continue;
          if (bytecodeBlocks.contains(block))
            return true;
          Operation *terminator = block->getTerminator();
          if (sim::isSuspensionOp(terminator))
            continue;
          llvm::append_range(pending, terminator->getSuccessors());
        }
        return false;
      };
      SmallVector<uint32_t> &continuations =
          aotBytecodeContinuations[entry.first];
      if (activationRequiresBytecode(&function.getBody().front()))
        continuations.push_back(0);
      for (const ProcessSuspension &suspension : entry.second->getSuspensions())
        if (activationRequiresBytecode(suspension.continuation)) {
          continuations.push_back(suspension.continuationID);
        }
      llvm::sort(continuations);
      continuations.erase(
          std::unique(continuations.begin(), continuations.end()),
          continuations.end());
    }
  }
  if (useAOT) {
    FailureOr<SmallVector<NativePeriodicAlias>> aliases =
        buildNativePeriodicAliasPlan(module, *stateLayout,
                                     aotEligibility.getActorSlots(),
                                     periodicClocks);
    if (failed(aliases))
      return failure();
    periodicAliases = std::move(*aliases);
  }
  // A partial Auto island needs a generated executor for every fanout entry.
  // A continuation that reaches a bytecode block has none unless it is a
  // runtime checkpoint, and a coordinator left without any executor cannot be
  // materialized. Detect both here: once packed lowering has emitted static
  // NBA staging, the late owner check can no longer fall back.
  bool bytecodeFanoutOwner = false;
  bool executorDemand = false;
  if (useAOT && nativeScheduler == schedule::NativeSchedulerMode::Auto &&
      !aotEligibility.isFullyEligible() && staticFanoutPlan.exact) {
    llvm::DenseMap<uint32_t, sim::SimFuncOp> actorsBySlot;
    if (metadataDesign)
      sim::forEachDesignOp(metadataDesign, [&](sim::SimFuncOp actor) {
        if (std::optional<uint32_t> slot = aotActorSlotFor(actor))
          actorsBySlot.try_emplace(*slot, actor);
      });
    // A finite initial bootstrap needs no executor when a periodic clock
    // exists: it stays runtime-owned (classifyInitialBootstrapSite). A repeat
    // loop may wait on any root, as before; a once-reached wait qualifies only
    // on a periodic source, which the periodic preparation drains edge by
    // edge before the generated loop owns the calendar
    // (watchesPeriodicSource).
    auto finiteInitialBootstrap = [&](sim::SimFuncOp actor,
                                      const talos_rt_static_fanout_entry
                                          &entry) {
      if (periodicClocks.empty() ||
          actor.getEntryKind() != sim::EntryKind::Initial)
        return false;
      InitialBootstrap kind =
          classifyInitialBootstrapSite(actor, entry.continuation);
      return kind == InitialBootstrap::Loop ||
             (kind == InitialBootstrap::Once &&
              watchesPeriodicSource(*stateLayout, periodicClocks,
                                    sourceCalendarAliases(), entry));
    };
    for (const talos_rt_static_fanout_entry &entry : staticFanoutPlan.entries) {
      // The periodic loop forwards an alias entry itself (see
      // isNativePeriodicAliasEntry).
      if (isNativePeriodicAliasEntry(sourceCalendarAliases(), entry))
        continue;
      sim::SimFuncOp actor = actorsBySlot.lookup(entry.actor_slot);
      if (!actor) {
        executorDemand = true;
        continue;
      }
      if (finiteInitialBootstrap(actor, entry))
        continue;
      bool runtimeRegion = hasRuntimeRegionWait(actor, entry.continuation);
      if (!runtimeRegion)
        executorDemand = true;
      IntegerAttr codeUnit = actor.getCodeUnitIdAttr();
      // An admitted actor reaches the generated coordinator only through a
      // direct body: a cloned eval body, a fusion member, a generated region
      // or an exact runtime checkpoint. Eval bodies are cloned only for
      // designs the early pipeline certified as cost-effective, so a partial
      // island can hold an actor, such as a concurrent assertion that spawns
      // its report, with no body. Its fanout then has no executor, and the
      // late owner check cannot fall back once static NBA staging exists.
      bool checkpoint =
          codeUnit &&
          runtimeCheckpointContinuations.contains(
              {codeUnit.getUInt(), entry.continuation});
      if (!checkpoint && !runtimeRegion &&
          !::talos::schedule::has<::talos::schedule::Field::EvalBody>(actor) &&
          !::talos::schedule::has<::talos::schedule::Field::EvalFusionGroup>(
              actor) &&
          !::talos::schedule::has<schedule::metadata::nativeRegionBody>(
              actor)) {
        bytecodeFanoutOwner = true;
        if (detailedTiming)
          llvm::errs() << "partial eval disabled: fanout owner without a "
                          "direct body actor="
                       << entry.actor_slot
                       << " continuation=" << entry.continuation
                       << " function=" << actor.getSymName()
                       << " source=" << actor.getLoc() << '\n';
        sim::reportProcessFallback(
            module, "eval-disabled", "fanout-owner-without-direct-body", actor,
            actor.getLoc(),
            ("continuation=" + Twine(entry.continuation)).str());
        // The decision needs one owner; the report lists every one.
        if (native::isFallbackReportEnabled(module))
          continue;
        break;
      }
      auto bytecode = aotBytecodeContinuations.find(actor.getOperation());
      if ((runtimeRegion &&
           actor.getHomeRegion() == sim::EventRegion::Observed) ||
          bytecode == aotBytecodeContinuations.end() ||
          !llvm::is_contained(bytecode->second, entry.continuation) ||
          (codeUnit && runtimeCheckpointContinuations.contains(
                           {codeUnit.getUInt(), entry.continuation})))
        continue;
      bytecodeFanoutOwner = true;
      if (detailedTiming)
        llvm::errs() << "partial eval disabled: bytecode fanout owner actor="
                     << entry.actor_slot
                     << " continuation=" << entry.continuation << '\n';
      sim::reportProcessFallback(
          module, "eval-disabled", "bytecode-fanout-owner", actor,
          actor.getLoc(), ("continuation=" + Twine(entry.continuation)).str());
      if (native::isFallbackReportEnabled(module))
        continue;
      break;
    }
    if (!bytecodeFanoutOwner && !executorDemand) {
      if (detailedTiming)
        llvm::errs() << "partial eval disabled: no generated executor\n";
      native::reportFallback(module, {"eval-disabled", "no-generated-executor",
                                      {}, module.getLoc(), std::nullopt, {}});
    }
  }
  // The packed NBA lowering below emits references to generated schedule
  // globals. Decide a partial Auto fallback before that irreversible rewrite.
  // A checkpoint still needs dispatch, but supplies no direct work.
  // Count only surviving activation entries.
  // Handoffs depend on their entry and an ordered NBA can move even an
  // admitted body back to the runtime (IEEE 1800-2023 4.6).
  bool noDirectWork =
      checkDirectWork && llvm::none_of(directCandidates, [](auto fn) {
        return !schedule::has<evalRuntimeNBARequiredAttr>(fn);
      });
  if (nativeScheduler == schedule::NativeSchedulerMode::Auto &&
      (noDirectWork || (!aotEligibility.isFullyEligible() &&
                        (!staticFanoutPlan.exact || unsharedEval ||
                         bytecodeFanoutOwner || !executorDemand)))) {
    if (noDirectWork) {
      if (detailedTiming)
        llvm::errs() << "talos eval replan: no direct executor, using the "
                        "generic scheduler\n";
      native::reportFallback(module, {"eval-disabled",
                                      "no-generated-executor",
                                      {},
                                      module.getLoc(),
                                      std::nullopt,
                                      {}});
    }
    if (unsharedEval)
      native::reportFallback(module, *unsharedEval);
    native::reportFallback(module,
                           {"aot-disabled",
                            "partial-auto-fallback",
                            {},
                            module.getLoc(),
                            std::nullopt,
                            !staticFanoutPlan.exact ? "inexact-static-fanout"
                            : unsharedEval          ? unsharedEval->reason.str()
                            : bytecodeFanoutOwner   ? "bytecode-fanout-owner"
                                                    : "no-executor-demand"});
    useAOT = false;
    schedule::remove<schedule::Field::EvalRuntimeCalendar>(module);
    // The exact transition set belongs to the discarded eval fanout plan.
    // Generic scheduling must check direct-state writes for transitions again.
    stateLayout->transitionHandlesExact = false;
    stateLayout->transitionHandles.clear();
    staticControl = false;
    staticFanout = false;
    staticNBA = false;
    materializeNBAAccumulators = false;
    cleanSuperstep = false;
    staticEvalIsland = false;
    aotBytecodeContinuations.clear();
    periodicClocks.clear();
    periodicAliases.clear();
    stateLayout->clockFacts.waveforms.clear();
    stateLayout->clockFacts.exclusiveAfterStartup.clear();
  }
  // Auto selects the generated eval form after the closed-world slot and
  // fanout proofs exist. A periodic clock enables run-until compression;
  // clockless designs retain calendar ownership in the trusted AOT node loop
  // and still use generated event-driven coordinators.
  if (nativeScheduler == schedule::NativeSchedulerMode::Auto &&
      !::talos::schedule::has<
          ::talos::schedule::Field::NativeSchedulerEvalDeclined>(module)) {
    evalScheduler = cleanSuperstep && staticFanoutPlan.exact && !unsharedEval;
    if (unsharedEval && useAOT)
      native::reportFallback(module, *unsharedEval);
  }
  if ((staticSpecialization || vpi.requiresPublicationGuards()) && useAOT) {
    FailureOr<SmallVector<talos_rt_static_actor_root>> dependencies =
        buildNativeStaticActorRootPlan(
            module, *stateLayout, aotEligibility.getActorSlots(),
            checkpointOnlyActors, vpi, writableVPIUnscopedActors);
    if (failed(dependencies))
      return failure();
    staticActorRoots = std::move(*dependencies);
  }
  if (useAOT) {
    FailureOr<NativeThreeTierPlan> planned =
        buildNativeThreeTierPlan(module, *stateLayout);
    if (failed(planned))
      return failure();
    threeTierPlan = std::move(*planned);
  }

  return success();
}

LogicalResult NativePipelineAnalysis::planOwnership() {
  if (bytecodeOnly)
    return success();

  // All direct bodies and wrappers exist now. Ownership selection only changes
  // their metadata, so share indexes throughout the selected call closures.
  SymbolTableCollection evalSymbols;

  // Resolve typed graph-fusion membership before eval ownership.  Fusion may
  // replace several source actor continuations with one outlined
  // module-instance body, so the source-owner set must be expanded while the
  // current compute graph and its fusion certificate are both available.
  aotFusionGroups = std::move(preLowerFusionOwners);
  DenseMap<uint64_t, uint32_t> fusionGroupsBySourceCodeUnit =
      std::move(preLowerFusionSourceCodeUnits);
  DenseMap<uint32_t, uint32_t> fragmentFusionGroups;
  if (useAOT) {
    ArrayAttr fusions =
        ::talos::schedule::get<schedule::metadata::staticFusion>(
            metadataDesign);
    schedule::ComputeGraphAttr graph = metadataDesign.getComputeGraphAttr();
    if (fusions && graph) {
      for (Attribute fusionAttribute : fusions) {
        auto fusion = dyn_cast<schedule::ComputeFusionAttr>(fusionAttribute);
        if (!fusion)
          return metadataDesign.emitOpError(
                     "has malformed static fusion metadata"),
                 failure();
        for (int64_t fragmentIndex : fusion.getFragments().asArrayRef()) {
          if (fragmentIndex < 0 ||
              static_cast<uint64_t>(fragmentIndex) >= graph.getNodes().size())
            return metadataDesign.emitOpError(
                       "static fusion references an invalid compute fragment"),
                   failure();
          auto [entry, inserted] = fragmentFusionGroups.try_emplace(
              static_cast<uint32_t>(fragmentIndex), fusion.getId());
          if (!inserted && entry->second != fusion.getId())
            return metadataDesign.emitOpError(
                       "compute fragment appears in multiple fusion groups"),
                   failure();
        }
      }
    }
  }
  // Static fanout has already resolved the final physical actor/site pair
  // before packed lowering rewrites CFGs. Join that stable plan to fusion by
  // current-generation graph fragment, avoiding all post-rewrite block
  // ordinal lookups.
  for (const auto &[sourceOwner, fragments] : staticFanoutPlan.fragments) {
    uint32_t sourceGroup = UINT32_MAX;
    // An owner has a group only when that group covers every fragment of it.
    // A partially covered owner shares one fragment with a fused body while
    // keeping the rest outside it, or in a second group: one always block can
    // have loops that fuse with different neighbors. The group then belongs to
    // the fragment, not to the owner, and claiming it would contradict the
    // owner's body certificate. The owner's own body still runs its wait.
    bool coveredByOneGroup = true;
    for (uint32_t fragment : fragments) {
      auto group = fragmentFusionGroups.find(fragment);
      if (group == fragmentFusionGroups.end() ||
          (sourceGroup != UINT32_MAX && sourceGroup != group->second)) {
        coveredByOneGroup = false;
        break;
      }
      sourceGroup = group->second;
    }
    if (sourceGroup != UINT32_MAX && coveredByOneGroup) {
      auto [entry, inserted] =
          aotFusionGroups.try_emplace(sourceOwner, sourceGroup);
      if (!inserted && entry->second != sourceGroup)
        return module.emitError(
            "physical fanout owner disagrees with its fusion certificate");
    }
  }
  // Source provenance refers to (actor slot, continuation). Count its exact
  // implementations once; an executor does not count as its own sibling.
  DenseMap<std::pair<uint32_t, uint32_t>, unsigned> exactBodyCounts;
  for (const NativeDirectFragment &body : *directFragments)
    if (!body.instanceCoordinator)
      ++exactBodyCounts[{body.actorSlot, body.continuation}];
  // Expand a fused executor through typed physical owners, then attach only
  // current-generation graph fragments for ownership and SCC analysis.
  for (NativeDirectFragment &direct : *directFragments) {
    if (direct.fusionGroup == UINT32_MAX)
      direct.fusionGroup =
          fusionGroupFor(direct.actorSlot, direct.continuation);
    if (direct.fusionGroup == UINT32_MAX)
      for (uint64_t codeUnit : direct.sourceCodeUnits)
        if (auto group = fusionGroupsBySourceCodeUnit.find(codeUnit);
            group != fusionGroupsBySourceCodeUnit.end()) {
          if (direct.fusionGroup != UINT32_MAX &&
              direct.fusionGroup != group->second)
            return module.emitError(
                "direct eval body crosses multiple fusion groups");
          direct.fusionGroup = group->second;
        }
    llvm::sort(direct.sourceOwners);
    direct.sourceOwners.erase(
        std::unique(direct.sourceOwners.begin(), direct.sourceOwners.end()),
        direct.sourceOwners.end());
    if (direct.fusionGroup == UINT32_MAX)
      for (auto sourceOwner : direct.sourceOwners)
        if (auto group = aotFusionGroups.find(sourceOwner);
            group != aotFusionGroups.end()) {
          if (direct.fusionGroup != UINT32_MAX &&
              direct.fusionGroup != group->second)
            return module.emitError(
                "direct eval body crosses multiple fusion groups");
          direct.fusionGroup = group->second;
        }
    // IEEE 1800-2023 4.5, 9.4.2: consume readiness only for activations
    // actually executed by this body. The collected source-owner/call-closure
    // certificate provides that coverage; a fusion group ID is provenance.
    // Rebuilt graph groups can contain other preserved physical activations,
    // including consumers made ready by a VPI deposit (38.34).
    for (auto sourceOwner : direct.sourceOwners) {
      // Stable source-owner metadata on an ordinary generated body records
      // provenance, not whole-group execution. It may recover coverage for a
      // source activation erased by fusion, but a preserved exact body keeps
      // ownership of its own physical fragment. An explicit instance
      // coordinator is different: it replaces every certified source
      // activation in the group and therefore retains complete coverage.
      unsigned self = direct.actorSlot == sourceOwner.first &&
                      direct.continuation == sourceOwner.second;
      bool preservedExactBody =
          !direct.instanceCoordinator && exactBodyCounts.lookup(sourceOwner) > self;
      if (preservedExactBody)
        continue;
      if (auto fragments = staticFanoutPlan.fragments.find(sourceOwner);
          fragments != staticFanoutPlan.fragments.end())
        llvm::append_range(direct.fragmentIDs, fragments->second);
    }
    llvm::sort(direct.fragmentIDs);
    direct.fragmentIDs.erase(
        std::unique(direct.fragmentIDs.begin(), direct.fragmentIDs.end()),
        direct.fragmentIDs.end());
  }

  if (evalScheduler && native::has<native::ReadableEvalState>(module) &&
      metadataDesign) {
    DenseSet<uint32_t> captureSlots;
    for (auto actor : metadataDesign.getOps<sim::SimFuncOp>())
      if (schedule::hasEvalRoles(actor, schedule::EvalRole::ClockedKernel))
        if (auto slot = aotActorSlotFor(actor))
          captureSlots.insert(*slot);
    for (auto &direct : *directFragments)
      direct.readClockCaptureOnly =
          captureSlots.contains(direct.actorSlot) &&
          !direct.instanceCoordinator && !direct.initialActivation &&
          !direct.deferred && !direct.runtimeCheckpoint &&
          !direct.tier2Convergence;
  }
  if (evalScheduler) {
    FailureOr<NativeEvalOwnershipPlan> ownership =
        buildNativeEvalOwnershipPlan(module, *stateLayout, staticFanoutPlan,
                                     *directFragments, sourceCalendarAliases());
    if (failed(ownership))
      return failure();
    evalOwnership = std::move(*ownership);
    // An initial procedure executes once (IEEE 1800-2023 9.2.1), but generated
    // code selects the owner of its wait at every later change of the signal,
    // too, whether the signal is a clock or written by another process. Check
    // that the exact signal wait is still armed before publishing a checkpoint;
    // the common calendar makes that check when it publishes a change.
    if (metadataDesign) {
      // One without an exit, such as initial forever, never finishes.
      auto canReturn = [](sim::SimFuncOp actor) {
        return llvm::any_of(actor.getBody(), [](Block &block) {
          return isa<sim::SimReturnOp>(block.getTerminator());
        });
      };
      llvm::SmallDenseSet<uint32_t, 8> initialSlots;
      for (auto actor : metadataDesign.getOps<sim::SimFuncOp>())
        if (actor.getEntryKind() == sim::EntryKind::Initial && canReturn(actor))
          if (auto slot = aotActorSlotFor(actor))
            initialSlots.insert(*slot);
      llvm::SmallDenseSet<unsigned, 8> guarded;
      const size_t entryCount = staticFanoutPlan.entries.size();
      for (size_t index = 0; index != 2 * entryCount; ++index) {
        // A clock and an ordinary writer can select different owners.
        const NativeEvalFanoutOwner &owner =
            index < entryCount
                ? evalOwnership.fanoutOwners[index]
                : evalOwnership.periodicFanoutOwners[index - entryCount];
        const auto &entry = staticFanoutPlan.entries[index % entryCount];
        if (owner.kind != NativeEvalFanoutOwnerKind::Direct ||
            !initialSlots.contains(entry.actor_slot) ||
            !(*directFragments)[owner.directFragment].runtimeCheckpoint ||
            !guarded.insert(owner.directFragment).second)
          continue;
        const NativeDirectFragment &checkpoint =
            (*directFragments)[owner.directFragment];
        auto wrapper = evalSymbols.lookupSymbolIn<LLVM::LLVMFuncOp>(
            module, FlatSymbolRefAttr::get(context, checkpoint.wrapper));
        if (!wrapper)
          return module.emitError("checkpoint wrapper is missing");
        auto query = NativeRuntimeEntry::SchedulerSignalWaitArmed;
        declareNativeRuntime(module, query);
        Block &start = wrapper.getBody().front();
        Block *armed = start.splitBlock(start.begin());
        OpBuilder builder(context);
        Block *unarmed = builder.createBlock(&wrapper.getBody());
        Location loc = wrapper.getLoc();
        Type i32 = builder.getI32Type();
        LLVM::ReturnOp::create(builder, loc,
                               llvmConstant(builder, loc, i32, TALOS_RT_OK));
        builder.setInsertionPointToEnd(&start);
        Value actor = llvmConstant(builder, loc, i32, checkpoint.actorSlot);
        Value continuation =
            llvmConstant(builder, loc, i32, checkpoint.continuation);
        Value live = LLVM::CallOp::create(
                         builder, loc, TypeRange{i32},
                         getNativeRuntimeCallee(context, query),
                         ValueRange{start.getArgument(0), actor, continuation})
                         .getResult();
        Value isArmed = arith::CmpIOp::create(
            builder, loc, arith::CmpIPredicate::ne, live,
            llvmConstant(builder, loc, i32, 0));
        cf::CondBranchOp::create(builder, loc, isArmed, armed, unarmed);
      }
    }
    // IEEE 1800-2023 9.4.2: an entry without a generated owner keeps a
    // runtime-routed wait, for example a testbench loop that carries
    // plusarg state. A generated writer of its root (a forwarded clock copy)
    // must publish through the runtime transition bridge, as for any other
    // runtime observer; a generated ready bit cannot resume that waiter.
    for (auto [entryIndex, entry] : llvm::enumerate(staticFanoutPlan.entries))
      if (entryIndex < evalOwnership.fanoutOwners.size() &&
          evalOwnership.fanoutOwners[entryIndex].kind ==
              NativeEvalFanoutOwnerKind::Runtime &&
          staticFanoutPlan.runtimeTransitionStates.insert(entry.static_state)
              .second)
        staticFanoutPlan.runtimeRoutedTransitionStates.insert(
            entry.static_state);
    if (schedule::has<schedule::Field::EvalRuntimeCalendar>(module))
      collectWatchedRanges(staticFanoutPlan, evalOwnership.fanoutOwners);
    // Exact unfused actor/continuation ownership is resolved against the
    // current static-fanout plan. Transfer that plan's current-generation
    // fragment coverage to the direct body so downstream closure/SCC
    // analysis sees the same physical nodes. This replaces the old unsafe
    // FragmentABI ordinal fallback.
    for (auto [entryIndex, entry] : llvm::enumerate(staticFanoutPlan.entries)) {
      if (entryIndex >= evalOwnership.fanoutOwners.size())
        return module.emitError("eval ownership plan is incomplete"), failure();
      const NativeEvalFanoutOwner &owner =
          evalOwnership.fanoutOwners[entryIndex];
      if (owner.kind != NativeEvalFanoutOwnerKind::Direct ||
          owner.directFragment >= directFragments->size())
        continue;
      auto coverage = staticFanoutPlan.fragments.find(
          {entry.actor_slot, entry.continuation});
      if (coverage == staticFanoutPlan.fragments.end())
        continue;
      llvm::append_range((*directFragments)[owner.directFragment].fragmentIDs,
                         coverage->second);
    }
    for (NativeDirectFragment &direct : *directFragments) {
      llvm::sort(direct.fragmentIDs);
      direct.fragmentIDs.erase(
          std::unique(direct.fragmentIDs.begin(), direct.fragmentIDs.end()),
          direct.fragmentIDs.end());
    }
  }

  // A declined owner keeps its four-state body, so the runtime call stays
  // inline. Admitting it to the generated closure would trip the closure
  // verifier, or reduce the activation to a bare checkpoint publication that
  // drops the body's NBA staging.
  if (evalScheduler) {
    std::string unsupportedCheckpointOwner;
    Location unsupportedLoc = module.getLoc();
    for (const NativeDirectFragment &direct : *directFragments) {
      auto wrapper =
          evalSymbols.getSymbolTable(module).lookup<LLVM::LLVMFuncOp>(
              direct.wrapper);
      if (!wrapper)
        continue;
      auto owner = ::talos::schedule::get<
          schedule::metadata::evalUnsupportedCheckpointOwner>(wrapper);
      if (!owner)
        continue;
      unsupportedCheckpointOwner =
          "an eval owner keeps an unguarded runtime leaf in " +
          owner.getValue().str();
      unsupportedLoc = wrapper.getLoc();
      break;
    }
    if (!unsupportedCheckpointOwner.empty()) {
      if (nativeScheduler != schedule::NativeSchedulerMode::Auto)
        return emitError(unsupportedLoc, unsupportedCheckpointOwner), failure();
      if (detailedTiming)
        llvm::errs() << "generated eval disabled: "
                     << unsupportedCheckpointOwner << '\n';
      native::reportFallback(module,
                             {"eval-disabled", "unguarded-runtime-leaf", {},
                              unsupportedLoc, std::nullopt,
                              unsupportedCheckpointOwner});
      evalScheduler = false;
    }
  }

  // A direct body may claim a Tier-2 SCC only after every typed source owner
  // has been resolved to current-graph coverage. Until SCC-only functions are
  // outlined, every direct executor that intersects a convergence group runs
  // in the generated coordinator's global dirty-mask fixpoint. Clearing each
  // such owner's bit before execution preserves self- and cross-owner
  // republication; the union of direct owners must still cover the SCC.
  if (evalScheduler) {
    std::string invalidConvergenceOwnership;
    Location unownedProcess = module.getLoc();
    // Report a direct executor that runs in the convergence fixpoint.
    std::function<void(NativeDirectFragment &, StringRef, std::string)>
        reportTier2;
    if (native::isFallbackReportEnabled(module))
      reportTier2 = [&](NativeDirectFragment &direct, StringRef reason,
                        std::string detail) {
        auto body = evalSymbols.getSymbolTable(metadataDesign)
                        .lookup<sim::SimFuncOp>(direct.body);
        native::reportFallback(
            module, {"tier2", reason, direct.body,
                     body ? std::optional<Location>(body.getLoc())
                          : std::nullopt,
                     std::nullopt, std::move(detail)});
      };

    // Procedural event waits are not graph-level settling SCCs: projecting
    // every sensitivity edge through its resume edge would make every
    // repeating clocked process look cyclic. A direct executor nevertheless
    // has to retain a publication that reactivates an earlier wait in that
    // same executor. Detect that local feedback by following only the
    // process-order/resume path from the watched suspension back to the
    // publishing fragment. The generated coordinator will then consume the
    // old ready bit before execution, allowing the new occurrence to remain
    // queued for the next activation.
    if (schedule::ComputeGraphAttr graph =
            metadataDesign.getComputeGraphAttr()) {
      SmallVector<SmallVector<uint32_t>> proceduralSuccessors(
          graph.getNodes().size());
      SmallVector<SmallVector<schedule::ComputeEdgeAttr, 0>> sensitivityBySource(
          graph.getNodes().size());
      for (Attribute attribute : graph.getEdges()) {
        auto edge = cast<schedule::ComputeEdgeAttr>(attribute);
        if (edge.getKind() == schedule::ComputeEdgeKind::ProcessOrder ||
            edge.getKind() == schedule::ComputeEdgeKind::Resume)
          proceduralSuccessors[edge.getSource()].push_back(edge.getTarget());
        else if (edge.getKind() == schedule::ComputeEdgeKind::Sensitivity)
          sensitivityBySource[edge.getSource()].push_back(edge);
      }
      for (auto [owner, direct] : llvm::enumerate(*directFragments)) {
        llvm::SmallDenseSet<uint32_t, 16> members(direct.fragmentIDs.begin(),
                                                  direct.fragmentIDs.end());
        // Only an edge whose endpoints both belong to this activation can
        // close a local feedback path. Do not rescan the design for each owner.
        SmallVector<schedule::ComputeEdgeAttr, 4> localEdges;
        for (uint32_t source : direct.fragmentIDs)
          llvm::append_range(localEdges, sensitivityBySource[source]);
        for (schedule::ComputeEdgeAttr sensitivity : localEdges) {
          if (!members.contains(sensitivity.getTarget()))
            continue;
          SmallVector<uint32_t> pending{sensitivity.getTarget()};
          llvm::SmallDenseSet<uint32_t, 16> visited;
          while (!pending.empty()) {
            uint32_t fragment = pending.pop_back_val();
            if (!visited.insert(fragment).second)
              continue;
            if (fragment == sensitivity.getSource()) {
              direct.tier2Convergence = true;
              if (reportTier2)
                localFeedbackEdges.insert({owner, sensitivity});
              break;
            }
            for (uint32_t successor : proceduralSuccessors[fragment])
              if (members.contains(successor))
                pending.push_back(successor);
          }
          if (direct.tier2Convergence)
            break;
        }
      }
    }

    bool refineConvergence =
        ((staticEvalIsland &&
          schedule::has<schedule::Field::EvalRuntimeCalendar>(module)) ||
         (native::has<native::ReadableEvalState>(module) && cleanSuperstep &&
          aotEligibility.isFullyEligible())) &&
        staticFanoutPlan.exact &&
        native::has<native::ClosedExecutable>(module) && !vpi.allowsWrite() &&
        !hasLanguageOverride;
    llvm::DenseSet<StringAttr> rankedFrameFunctions;
    if (vpi.requiresPublicationGuards() && !vpi.allowsWrite() &&
        staticFanoutPlan.exact) {
      llvm::DenseSet<uint32_t> framedSlots;
      for (const auto &row : staticFanoutPlan.entries)
        if (row.reserved & TALOS_RT_FANOUT_RANKED_WAIT)
          framedSlots.insert(row.actor_slot);
      for (Operation *op : rankedActiveActors) {
        auto function = cast<sim::SimFuncOp>(op);
        if (auto slot = aotActorSlotFor(function);
            slot && framedSlots.contains(*slot))
          rankedFrameFunctions.insert(function.getSymNameAttr());
      }
    }
    DenseMap<uint32_t, SmallVector<unsigned, 1>> ownersOfFragment;
    for (auto [index, direct] : llvm::enumerate(*directFragments))
      for (uint32_t member : direct.fragmentIDs)
        ownersOfFragment[member].push_back(index);
    DenseMap<uint32_t, schedule::ComputeGroupAttr> convergenceGroupOf;
    if (threeTierPlan.sourceGraph)
      for (Attribute regionAttr : threeTierPlan.sourceGraph.getRegions())
        for (Attribute groupAttr :
             cast<schedule::ComputeRegionAttr>(regionAttr).getGroups()) {
          auto group = cast<schedule::ComputeGroupAttr>(groupAttr);
          if (group.getSchedule() != schedule::ComputeScheduleKind::Convergence)
            continue;
          for (int64_t member : group.getFragments().asArrayRef())
            convergenceGroupOf[static_cast<uint32_t>(member)] = group;
        }
    for (auto [groupIndex, kernel] : llvm::enumerate(threeTierPlan.kernels)) {
      if (kernel.tier != schedule::SchedulerTierKind::Tier2 ||
          kernel.schedule != schedule::ComputeScheduleKind::Convergence)
        continue;
      SmallVector<unsigned, 4> owners;
      for (uint32_t member : kernel.memberIDs) {
        auto found = ownersOfFragment.find(member);
        if (found != ownersOfFragment.end())
          llvm::append_range(owners, found->second);
      }
      llvm::sort(owners);
      owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
      for (unsigned owner : owners) {
        auto &direct = (*directFragments)[owner];
        if (refineConvergence && !direct.tier2Convergence)
          sourceConvergenceGroups.insert({owner, groupIndex});
        else if (reportTier2 && !direct.tier2Convergence)
          reportTier2(direct, "process-scc",
                      "kernel=" + std::to_string(kernel.id) + " members=" +
                          std::to_string(kernel.memberIDs.size()));
        direct.tier2Convergence = true;
      }
      if (owners.empty()) {
        // Ranked Active frames rearm their original event controls between
        // statements. Their exact fanout drives this entire convergence SCC
        // at Tier 2 even when none of its members owns a direct eval body.
        if (!rankedFrameFunctions.empty() && !kernel.memberIDs.empty() &&
            llvm::all_of(kernel.memberIDs, [&](uint32_t member) {
              auto nodes = threeTierPlan.sourceGraph.getNodes();
              if (member >= nodes.size())
                return false;
              auto node =
                  dyn_cast<schedule::ComputeFragmentAttr>(nodes[member]);
              return node && rankedFrameFunctions.contains(
                                 node.getFunction().getAttr());
            }))
          continue;
        // Named-event synchronization is always runtime-owned (IEEE 1800-2023
        // 15.5): no generated eval body owns a named-event wait, and the
        // runtime scheduler drains event wakeups directly.
        if (!kernel.memberIDs.empty() &&
            llvm::all_of(kernel.memberIDs, [&](uint32_t member) {
              auto nodes = threeTierPlan.sourceGraph.getNodes();
              if (member >= nodes.size())
                return false;
              auto node =
                  dyn_cast<schedule::ComputeFragmentAttr>(nodes[member]);
              if (!node)
                return false;
              auto body = evalSymbols.getSymbolTable(metadataDesign)
                              .lookup<sim::SimFuncOp>(
                                  node.getFunction().getAttr());
              if (!body || aotEligibility.getActorSlots().contains(body))
                return false;
              auto group = convergenceGroupOf.lookup(member);
              return group && !group.getFeedback().empty() &&
                     llvm::all_of(
                         group.getFeedback()
                             .getAsRange<schedule::ComputeEffectAttr>(),
                         [](schedule::ComputeEffectAttr effect) {
                           return effect.getTrigger() ==
                                  schedule::ComputeTriggerKind::Event;
                         });
            }))
          continue;
        std::string memberSummary;
        for (uint32_t member : kernel.memberIDs) {
          if (!memberSummary.empty())
            memberSummary += ",";
          memberSummary += std::to_string(member);
          if (member < threeTierPlan.sourceGraph.getNodes().size())
            if (auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(
                    threeTierPlan.sourceGraph.getNodes()[member])) {
              FlatSymbolRefAttr process = fragment.getFunction();
              memberSummary += (Twine("@") + process.getValue()).str();
              if (auto body = evalSymbols.getSymbolTable(metadataDesign)
                                  .lookup<sim::SimFuncOp>(process.getAttr());
                  body && member == kernel.memberIDs.front())
                unownedProcess = body.getLoc();
            }
        }
        std::string directSummary;
        for (const NativeDirectFragment &direct : *directFragments) {
          if (!directSummary.empty())
            directSummary += ",";
          directSummary +=
              (Twine(direct.actorSlot) + "/" + Twine(direct.continuation) + "[")
                  .str();
          for (uint32_t fragment : direct.fragmentIDs) {
            if (directSummary.back() != '[')
              directSummary += ",";
            directSummary += std::to_string(fragment);
          }
          directSummary += "]";
        }
        invalidConvergenceOwnership =
            (Twine("a Tier-2 SCC has no direct eval owner (kernel=") +
             Twine(kernel.id) + ", owner=" + Twine(kernel.owner) +
             ", members=" + memberSummary + ", direct=" + directSummary +
             ", clean=" + Twine(cleanSuperstep) + ", fanout=" +
             Twine(staticFanout) + ", island=" + Twine(staticEvalIsland) + ")")
                .str();
        break;
      }
    }
    if (!invalidConvergenceOwnership.empty()) {
      if (nativeScheduler != schedule::NativeSchedulerMode::Auto) {
        InFlightDiagnostic error =
            emitError(unownedProcess, "process cannot enter the eval schedule: "
                                      "it may trigger itself, directly or "
                                      "through others, and no generated eval "
                                      "body runs it");
        error.attachNote() << invalidConvergenceOwnership;
        return failure();
      }
      if (detailedTiming)
        llvm::errs() << "generated eval disabled: "
                     << invalidConvergenceOwnership << '\n';
      native::reportFallback(module,
                             {"eval-disabled", "tier2-scc-without-direct-owner",
                              {}, module.getLoc(), std::nullopt,
                              invalidConvergenceOwnership});
      evalScheduler = false;
      sourceConvergenceGroups.clear();
      for (NativeDirectFragment &direct : *directFragments)
        direct.tier2Convergence = false;
    }
  }

  if (evalScheduler) {
    SmallVector<sim::SimFuncOp> actorsBySlot(
        aotEligibility.getActorSlots().size());
    sim::forEachDesignOp(metadataDesign, [&](sim::SimFuncOp actor) {
      std::optional<uint32_t> slot = aotActorSlotFor(actor);
      if (slot && *slot < actorsBySlot.size())
        actorsBySlot[*slot] = actor;
    });
    auto isFiniteInitialBootstrap =
        [&](const talos_rt_static_fanout_entry &entry) {
      if (entry.actor_slot >= actorsBySlot.size())
        return false;
      sim::SimFuncOp actor = actorsBySlot[entry.actor_slot];
      if (!actor || actor.getEntryKind() != sim::EntryKind::Initial)
        return false;
      InitialBootstrap kind =
          classifyInitialBootstrapSite(actor, entry.continuation);
      return kind == InitialBootstrap::Loop ||
             (kind == InitialBootstrap::Once &&
              watchesPeriodicSource(*stateLayout, periodicClocks,
                                    sourceCalendarAliases(), entry));
    };
    llvm::SmallDenseSet<StringRef, 16> executors;
    for (auto [entryIndex, entry] : llvm::enumerate(staticFanoutPlan.entries)) {
      // A finite initial bootstrap is deliberately runtime-owned. Periodic
      // handoff drains this prefix and checks that no such waiter remains live
      // before entering the generated loop, so it is not a member of the
      // steady-state owner set (see finiteInitialBootstrap in planSchedule).
      if (!periodicClocks.empty() && isFiniteInitialBootstrap(entry))
        continue;
      if (entryIndex >= evalOwnership.fanoutOwners.size())
        return module.emitError("eval ownership plan is incomplete"), failure();
      const NativeEvalFanoutOwner &owner =
          evalOwnership.fanoutOwners[entryIndex];
      if (owner.kind == NativeEvalFanoutOwnerKind::PeriodicAlias)
        continue;
      if (owner.kind == NativeEvalFanoutOwnerKind::Runtime &&
          entry.actor_slot < actorsBySlot.size()) {
        sim::SimFuncOp actor = actorsBySlot[entry.actor_slot];
        if (actor && hasRuntimeRegionWait(actor, entry.continuation))
          continue;
        // The shared calendar executes this specific ranked continuation.
        // Its wake uses a static row; no generated body may consume it.
        if (actor && actor.getCodeUnitIdAttr() &&
            (entry.reserved &
             (TALOS_RT_FANOUT_RANKED_WAIT | TALOS_RT_FANOUT_DYNAMIC_WATCH)) &&
            schedule::has<schedule::Field::EvalRuntimeCalendar>(module) &&
            runtimeCheckpointContinuations.contains(
                {actor.getCodeUnitIdAttr().getUInt(), entry.continuation}))
          continue;
      }
      const NativeDirectFragment *direct =
          owner.kind == NativeEvalFanoutOwnerKind::Direct &&
                  owner.directFragment < directFragments->size()
              ? &(*directFragments)[owner.directFragment]
              : nullptr;
      if (!direct || direct->wrapper.empty()) {
        bool certifiedRuntimeNBAFallback = false;
        if (entry.actor_slot < actorsBySlot.size())
          if (sim::SimFuncOp actor = actorsBySlot[entry.actor_slot])
            if (auto body =
                    ::talos::schedule::get<::talos::schedule::Field::EvalBody>(
                        actor))
              if (sim::SimFuncOp evalBody =
                      evalSymbols.getSymbolTable(metadataDesign)
                          .lookup<sim::SimFuncOp>(body.getValue()))
                certifiedRuntimeNBAFallback =
                    ::talos::schedule::has<evalRuntimeNBARequiredAttr>(
                        evalBody);
        std::string detail;
        llvm::raw_string_ostream diagnostic(detail);
        diagnostic << "actor=" << entry.actor_slot
                   << " continuation=" << entry.continuation;
        if (entry.actor_slot < actorsBySlot.size() &&
            actorsBySlot[entry.actor_slot])
          diagnostic << " function="
                     << actorsBySlot[entry.actor_slot].getSymName();
        diagnostic << " planned=";
        if (auto planned = staticFanoutPlan.fragments.find(
                {entry.actor_slot, entry.continuation});
            planned != staticFanoutPlan.fragments.end())
          for (uint32_t fragment : planned->second)
            diagnostic << fragment << ",";
        diagnostic << " candidates=";
        for (const auto &candidate : *directFragments)
          if (candidate.actorSlot == entry.actor_slot) {
            diagnostic << "[" << candidate.continuation
                       << " group=" << candidate.fusionGroup
                       << " wrapper=" << candidate.wrapper << ":";
            for (uint32_t fragment : candidate.fragmentIDs)
              diagnostic << fragment << ",";
            diagnostic << " owners=";
            for (auto [actor, continuation] : candidate.sourceOwners)
              diagnostic << actor << "/" << continuation << ",";
            diagnostic << "]";
          }
        if (nativeScheduler != schedule::NativeSchedulerMode::Auto &&
            !certifiedRuntimeNBAFallback) {
          // Name the process and the wait no generated body resumes it at.
          Location location = module.getLoc();
          if (entry.actor_slot < actorsBySlot.size())
            if (sim::SimFuncOp actor = actorsBySlot[entry.actor_slot]) {
              location = actor.getLoc();
              const uint32_t continuation = entry.continuation;
              actor.walk([&](Operation *operation) {
                auto site = operation->getAttrOfType<
                    schedule::ContinuationSiteAttr>("site");
                if (site && site.getId() == continuation)
                  location = operation->getLoc();
              });
            }
          InFlightDiagnostic error = emitError(
              location, "process cannot enter the eval schedule: no generated "
                        "eval body resumes it at this wait");
          error.attachNote() << "eval exact owner miss: " << detail;
          return failure();
        }
        if (detailedTiming)
          llvm::errs()
              << (certifiedRuntimeNBAFallback
                      ? "generated eval disabled by runtime-ordered NBA owner: "
                      : "auto eval exact owner miss: ")
              << detail << '\n';
        if (certifiedRuntimeNBAFallback)
          ::talos::schedule::set<evalRuntimeNBAFallbackAttr>(
              module, UnitAttr::get(context));
        native::reportFallback(
            module, {"eval-disabled",
                     certifiedRuntimeNBAFallback ? "runtime-ordered-nba-owner"
                                                 : "exact-owner-miss",
                     {}, module.getLoc(), std::nullopt, detail});
        evalScheduler = false;
        break;
      }
      executors.insert(direct->wrapper);
    }
    if (executors.empty()) {
      if (detailedTiming)
        llvm::errs() << "generated eval coordinator capacity rejected: owners="
                     << executors.size() << '\n';
      native::reportFallback(module, {"eval-disabled", "no-executors", {},
                                      module.getLoc(), std::nullopt, {}});
      evalScheduler = false;
    }
  }

  // Auto's partial island is profitable only when the generated coordinator
  // has an exact executor for every admitted fanout entry. A late owner miss
  // must fall back to the generic scheduler, not the legacy hybrid wrapper:
  // the latter cannot claim a partially admitted actor's framed continuation.
  // Only the eval coordinator gives a runtime checkpoint actor's bytecode the
  // generated stores. The legacy hybrid would run that bytecode on the
  // runtime's own state copy, so an eval scheduler asked for by name is
  // refused with the first such process.
  if (firstCheckpoint && !evalScheduler && !aotEligibility.isFullyEligible()) {
    InFlightDiagnostic error =
        emitError(firstCheckpoint->process,
                  "the design cannot run on the eval scheduler: this process "
                  "needs the runtime, and the design keeps no generated eval "
                  "body; use --native-scheduler=auto or generic");
    error.attachNote(firstCheckpoint->cause)
        << "needs the runtime here: " << firstCheckpoint->reason;
    return failure();
  }
  if (nativeScheduler == schedule::NativeSchedulerMode::Auto &&
      !aotEligibility.isFullyEligible() && !evalScheduler) {
    if (staticNBA) {
      // The static NBA lowering cannot be undone here. When the driver can
      // compile the design again with the generic scheduler, ask for that.
      if (::talos::schedule::has<
              ::talos::schedule::Field::EvalClosureRetryAllowed>(module)) {
        native::reportFallback(module,
                               {"aot-disabled",
                                "generic-scheduler-retry",
                                {},
                                module.getLoc(),
                                std::nullopt,
                                "partial eval ownership failed after static "
                                "NBA lowering"});
        ::talos::schedule::set<::talos::schedule::Field::EvalOwnershipRejected>(
            module, UnitAttr::get(module.getContext()));
        return failure();
      }
      emitError(module.getLoc())
          << "partial eval ownership failed after static NBA lowering";
      return failure();
    }
    if (useAOT)
      native::reportFallback(module,
                             {"aot-disabled", "partial-eval-disabled", {},
                              module.getLoc(), std::nullopt, {}});
    useAOT = false;
    stateLayout->transitionHandlesExact = false;
    stateLayout->transitionHandles.clear();
    staticControl = false;
    staticFanout = false;
    staticNBA = false;
    cleanSuperstep = false;
    staticEvalIsland = false;
  }

  if (evalScheduler) {
    for (NativeDirectFragment &direct : *directFragments) {
      if (direct.twoStateWrapper.empty())
        continue;
      // The variant exists only when StateDomainAnalysis proved the complete
      // source-level call closure inductively two-state. Graph ownership and
      // continuation rebuilding decide when this body runs, but cannot
      // invalidate that value-domain proof. The selected body is entered only
      // after the canonical unknown-plane precondition below succeeds.
      sim::SimFuncOp body = evalSymbols.getSymbolTable(metadataDesign)
                                .lookup<sim::SimFuncOp>(direct.twoStateBody);
      if (!body)
        return module.emitError("selected eval variant body is missing");
      SmallVector<sim::SimFuncOp> pending{body};
      SmallVector<sim::SimFuncOp> closure;
      llvm::SmallPtrSet<Operation *, 8> seen;
      while (!pending.empty()) {
        sim::SimFuncOp selected = pending.pop_back_val();
        if (!seen.insert(selected.getOperation()).second)
          continue;
        closure.push_back(selected);
        selected.walk([&](sim::SimCallOp call) {
          sim::SimFuncOp callee = evalSymbols.getSymbolTable(metadataDesign)
                                      .lookup<sim::SimFuncOp>(call.getCallee());
          if (callee &&
              ::talos::schedule::has<
                  ::talos::schedule::Field::EvalInductiveTwoState>(callee))
            pending.push_back(callee);
        });
      }
      for (sim::SimFuncOp selected : closure)
        ::talos::schedule::set<::talos::schedule::Field::EvalSelectedTwoState>(
            selected, UnitAttr::get(context));
    }
    // Carry the selected-owner proof on the operation that consumes it.
    // Function conversion and NBA conversion are intentionally free to run in
    // either order, so an NBA pattern cannot safely inspect its parent op.
  }
  for (NativeDirectFragment &direct : *directFragments) {
    uint32_t physicalGroup =
        fusionGroupFor(direct.actorSlot, direct.continuation);
    if (direct.fusionGroup == UINT32_MAX)
      direct.fusionGroup = physicalGroup;
    else if (physicalGroup != UINT32_MAX && direct.fusionGroup != physicalGroup)
      return module.emitError(
          "direct eval body disagrees with its typed fusion group");
    if (direct.fusionGroup == UINT32_MAX)
      for (uint32_t fragment : direct.fragmentIDs) {
        auto group = fragmentFusionGroups.find(fragment);
        if (group == fragmentFusionGroups.end())
          continue;
        if (direct.fusionGroup != UINT32_MAX &&
            direct.fusionGroup != group->second)
          return module.emitError(
              "direct eval body crosses multiple fusion groups");
        direct.fusionGroup = group->second;
      }
  }
  if (detailedTiming && succeeded(directFragments) && !evalScheduler)
    printEvalInventory(*directFragments);
  markTiming("eval ownership and graph planning");

  return success();
}

/// The coordinator drains ordinary Active owners before it asks the runtime
/// to drain. It runs a deferred clocked kernel on return, before either side
/// resumes a #0 (IEEE 1800-2023 4.4.2.2, 4.4.2.3, 4.5).
static LogicalResult
verifyDeferredOwners(ModuleOp module,
                     const DenseMap<uint64_t, uint32_t> &actorSlotsByCodeUnit,
                     const ResolvedNativeEvalPlan &plan) {
  // Continuations inside a generated body, after an Active handoff. Only the
  // coordinator can run them, at any point of a time step (4.7).
  DenseSet<std::pair<uint32_t, uint32_t>> handoffs;
  const bool shared =
      schedule::has<schedule::Field::EvalRuntimeCalendar>(module);
  // Whether the waits of a continuation resume in Inactive and in Active.
  DenseMap<std::pair<uint32_t, uint32_t>, std::pair<bool, bool>> resumptions;
  module.walk([&](sim::SimFuncOp actor) {
    IntegerAttr codeUnit = actor.getCodeUnitIdAttr();
    if (!codeUnit)
      return;
    auto slot = actorSlotsByCodeUnit.find(codeUnit.getUInt());
    if (slot == actorSlotsByCodeUnit.end())
      return;
    for (Block &block : actor.getBody()) {
      Operation *wait = block.getTerminator();
      auto site = wait->getAttrOfType<schedule::ContinuationSiteAttr>("site");
      if (!site || !sim::isSuspensionOp(wait))
        continue;
      if (schedule::has<schedule::Field::EvalHandoffBodies>(actor) &&
          (schedule::has<schedule::Field::ActivePreemptionAfter>(wait) ||
           schedule::has<schedule::Field::ActivePreemptionRuns>(wait)))
        handoffs.insert({slot->second, site.getId()});
      auto region = wait->getAttrOfType<sim::EventRegionAttr>("resume_region");
      auto &[inactive, active] = resumptions[{slot->second, site.getId()}];
      (region && region.getValue() == sim::EventRegion::Inactive ? inactive
                                                                 : active) =
          true;
    }
  });
  uint32_t pastActive = 0, firstDeferred = UINT32_MAX;
  for (auto [owner, deferred] :
       llvm::zip_equal(plan.mergedFragments, plan.deferredOwners)) {
    auto [inactive, active] =
        resumptions.lookup({owner.actor_slot, owner.continuation});
    if (!shared && handoffs.contains({owner.actor_slot, owner.continuation}))
      return module.emitError("eval owner of actor ")
             << owner.actor_slot << " at continuation " << owner.continuation
             << " follows an Active handoff without a shared calendar";
    if (!active && !inactive)
      return module.emitError("eval owner of actor ")
             << owner.actor_slot << " at continuation " << owner.continuation
             << " has no wait";
    if (deferred ? active : inactive)
      return module.emitError("eval owner of actor ")
             << owner.actor_slot << " at continuation " << owner.continuation
             << (deferred ? " is" : " is not") << " deferred, unlike its wait";
    if (deferred)
      firstDeferred = std::min(firstDeferred, owner.bit);
    else
      pastActive = std::max(pastActive, owner.bit + 1);
  }
  if (pastActive > firstDeferred)
    return module.emitError("a deferred eval owner precedes an Active one");
  return success();
}

LogicalResult NativePipelineAnalysis::resolveEval(NativeRankTrial *trial) {
  if (bytecodeOnly)
    return success();
  if (useAOT) {
    // The production eval coordinator folds Tier-2 convergence ownership into
    // its ready-mask fixed point. Do not emit a second, disconnected schedule
    // graph: direct fragments classified above are the subkernels actually
    // called by run_until's coordinator.
    llvm::SmallDenseSet<uint32_t, 16> entrySlots;
    for (auto [rank, slot, continuation, fusionGroup] : rankedAOTNodes) {
      (void)rank;
      (void)fusionGroup;
      if (slot >= aotEligibility.getActorSlots().size())
        return module.emitError("AOT node references an invalid actor slot");
      if (continuation == 0)
        entrySlots.insert(slot);
    }
    if (entrySlots.size() != aotEligibility.getActorSlots().size())
      return module.emitError(
          "AOT node inventory is missing an actor entry continuation");
    llvm::sort(rankedAOTNodes);
    rankedAOTNodes.erase(
        std::unique(rankedAOTNodes.begin(), rankedAOTNodes.end()),
        rankedAOTNodes.end());
    executableNodes.reserve(rankedAOTNodes.size());
    for (auto [rank, slot, continuation, fusionGroup] : rankedAOTNodes) {
      (void)rank;
      executableNodes.push_back({slot, continuation, fusionGroup});
    }
    rootSlotZero =
        llvm::any_of(aotEligibility.getActorSlots(), [](const auto &entry) {
          auto function = dyn_cast_if_present<sim::SimFuncOp>(entry.first);
          return function &&
                 function.getEntryKind() == sim::EntryKind::RootInitializer &&
                 entry.second == 0;
        });
    if (evalScheduler) {
      // The physical fragments describe this graph even when no three-tier
      // schedule was materialized.
      auto graph =
          metadataDesign ? metadataDesign.getComputeGraphAttr() : nullptr;
      resolvedEval = resolveNativeEvalPlan(
          module, executableNodes, *stateLayout, staticNBAPlan,
          staticFanoutPlan, staticActorRoots, *directFragments, evalOwnership,
          graph, activationInputs, periodicClocks, sourceCalendarAliases(),
          hasLanguageOverride, trial);
      if (failed(resolvedEval))
        return failure();
      if (failed(verifyDeferredOwners(module, aotActorSlotsByCodeUnit,
                                      *resolvedEval)))
        return failure();
      const bool refineForwardPublications =
          (native::has<native::ReadableEvalState>(module) ||
           (!vpi.allowsRead() &&
            schedule::has<schedule::Field::EvalRuntimeCalendar>(module))) &&
          native::has<native::ClosedExecutable>(module) &&
          staticFanoutPlan.exact && !vpi.allowsWrite() && !hasLanguageOverride;
      if (!sourceConvergenceGroups.empty() || refineForwardPublications) {
        // A broad source wait can close a process SCC through a lane this
        // activation never consumes. The ranked graph includes runtime
        // boundary paths and the actual physical fanout. A repeatable owner
        // outside the cycle or a physically forward-only interior activation
        // can use the ordinary Tier-1 wake on each pass (4.3, 4.6, 9.4.2).
        // Nonrepeatable interiors keep their original ready predicate.
        llvm::StringSet<> singlePass;
        llvm::StringSet<> forwardOnly;
        for (const auto &node : resolvedEval->rankedNodes)
          if (node.owner < resolvedEval->mergedExecutors.size() &&
              ((node.repeatable && !node.cyclic) || node.forwardPublications) &&
              !node.clocked && !node.boundary) {
            singlePass.insert(resolvedEval->mergedExecutors[node.owner]);
            if (refineForwardPublications && node.forwardPublications)
              forwardOnly.insert(resolvedEval->mergedExecutors[node.owner]);
          }
        SymbolTable symbols(metadataDesign);
        unsigned promoted = 0;
        for (auto [ownerIndex, groupIndex] : sourceConvergenceGroups) {
          auto &owner = (*directFragments)[ownerIndex];
          if (!owner.runtimeCheckpoint && singlePass.contains(owner.wrapper)) {
            owner.tier2Convergence = false;
            ++promoted;
          } else if (native::isFallbackReportEnabled(module)) {
            const auto &kernel = threeTierPlan.kernels[groupIndex];
            auto body = symbols.lookup<sim::SimFuncOp>(owner.body);
            native::reportFallback(
                module,
                {"tier2", "process-scc", owner.body,
                 body ? std::optional<Location>(body.getLoc()) : std::nullopt,
                 std::nullopt,
                 "kernel=" + std::to_string(kernel.id) +
                     " members=" + std::to_string(kernel.memberIDs.size())});
          }
        }
        // A broad source self-edge is also conservative when every physical
        // publication of this activation has a strictly later recipient.
        // No external reader can add an HDL writer. A publishing frame still
        // uses its exact source wait when a callback observes the activation.
        for (auto &owner : *directFragments)
          if (owner.tier2Convergence && !owner.runtimeCheckpoint &&
              forwardOnly.contains(owner.wrapper)) {
            owner.tier2Convergence = false;
            ++promoted;
          }
        if (detailedTiming)
          llvm::errs() << "talos eval refined convergence: owners=" << promoted
                       << '\n';
      }
      if (detailedTiming)
        printEvalInventory(*directFragments);
      if (!localFeedbackEdges.empty()) {
        SymbolTable symbols(metadataDesign);
        for (auto [ownerIndex, edge] : localFeedbackEdges) {
          auto &owner = (*directFragments)[ownerIndex];
          if (!owner.tier2Convergence || owner.runtimeCheckpoint)
            continue;
          std::string detail = "edge=" + std::to_string(edge.getSource()) +
                               "->" + std::to_string(edge.getTarget());
          if (auto resource = edge.getResource())
            detail += " watch=" + std::to_string(resource.getDescriptor());
          auto body = symbols.lookup<sim::SimFuncOp>(owner.body);
          native::reportFallback(
              module,
              {"tier2", "local-feedback", owner.body,
               body ? std::optional<Location>(body.getLoc()) : std::nullopt,
               std::nullopt, std::move(detail)});
        }
      }
      // Source observers/overrides retain their ordered lifetime. Writable
      // VPI instead uses the existing scoped guards and exports the captured
      // continuation before a foreign cut (LRM 38.15/38.34, 4.9.4). The
      // writable service and Tier-2/3 routing are absent from off/read code.
      if (hasLanguageObserver || hasLanguageOverride ||
          !native::has<native::ClosedExecutable>(module)) {
        resolvedEval->transaction.roots.clear();
        resolvedEval->transaction.publicationRoots.clear();
      }
    }
  }

  return success();
}

LogicalResult NativePipelineAnalysis::planExecutableNodes() {
  if (bytecodeOnly)
    return success();
  for (auto &entry : analyses) {
    auto function = dyn_cast_if_present<sim::SimFuncOp>(entry.first);
    if (!function)
      return failure();
    NativeSchedulePlan schedule;
    schedule.initialRank = scheduleRanks->getEntryRank(entry.first).value_or(0);
    if (useAOT)
      schedule.actorSlot = aotActorSlotFor(function);
    if (schedule.actorSlot) {
      auto bytecode = aotBytecodeContinuations.find(entry.first);
      if (bytecode != aotBytecodeContinuations.end())
        schedule.bytecodeContinuations = bytecode->second;
    }
    DenseMap<uint32_t, uint32_t> continuationRanks;
    for (const ProcessSuspension &suspension : entry.second->getSuspensions()) {
      uint32_t rank =
          scheduleRanks->getBlockRank(suspension.continuation).value_or(0);
      auto [rankIt, inserted] =
          continuationRanks.try_emplace(suspension.continuationID, rank);
      if (!inserted && rankIt->second != rank)
        return suspension.operation->emitError(
            "continuation ID has inconsistent schedule ranks");
    }
    for (auto [continuation, rank] : continuationRanks)
      schedule.continuations.emplace_back(continuation, rank);
    llvm::sort(schedule.continuations, [](const auto &left, const auto &right) {
      return left.first < right.first;
    });
    if (schedule.actorSlot) {
      // Packed signature conversion may replace the entry block. Its old
      // pointer is not a stable schedule identity: a new block can reuse that
      // address and accidentally inherit another actor's rank. Use the same
      // captured actor-entry rank as the spawn helper.
      rankedAOTNodes.emplace_back(schedule.initialRank, *schedule.actorSlot, 0,
                                  UINT32_MAX);
      for (const ProcessSuspension &suspension : entry.second->getSuspensions())
        rankedAOTNodes.emplace_back(
            scheduleRanks->getBlockRank(suspension.continuation).value_or(0),
            *schedule.actorSlot, suspension.continuationID,
            fusionGroupFor(*schedule.actorSlot, suspension.continuationID));
    }
    processSchedules.insert({entry.first, std::move(schedule)});
  }

  return success();
}

std::optional<uint32_t>
NativePipelineAnalysis::aotActorSlotFor(sim::SimFuncOp actor) const {
  IntegerAttr codeUnit = actor ? actor.getCodeUnitIdAttr() : IntegerAttr{};
  if (!codeUnit)
    return std::nullopt;
  auto found = aotActorSlotsByCodeUnit.find(codeUnit.getUInt());
  if (found == aotActorSlotsByCodeUnit.end())
    return std::nullopt;
  return found->second;
}
uint32_t NativePipelineAnalysis::fusionGroupFor(uint32_t slot,
                                                uint32_t continuation) const {
  auto found = aotFusionGroups.find({slot, continuation});
  return found == aotFusionGroups.end() ? UINT32_MAX : found->second;
}
} // namespace talos::detail

namespace talos {
#define GEN_PASS_DEF_PLANNATIVEEXECUTABLENODESPASS
#define GEN_PASS_DEF_PLANNATIVESTATEPASS
#define GEN_PASS_DEF_PLANNATIVEACTORSPASS
#define GEN_PASS_DEF_PLANNATIVESCHEDULEPASS
#define GEN_PASS_DEF_PLANNATIVEEVALOWNERSHIPPASS
#define GEN_PASS_DEF_RESOLVENATIVEEVALSCHEDULEPASS
#define GEN_PASS_DEF_ADMITNATIVESTARTEDOWNERSPASS
#include "talos/Conversion/Passes.h.inc"
namespace {
class PlanNativeExecutableNodesPass final
    : public impl::PlanNativeExecutableNodesPassBase<
          PlanNativeExecutableNodesPass> {
  void runOnOperation() override {
    using Analysis = detail::NativePipelineAnalysis;
    auto cached = getCachedAnalysis<Analysis>();
    if (!cached) {
      getOperation().emitError("schedule-plan-native-executable-nodes requires "
                               "the native preparation pipeline analysis");
      return signalPassFailure();
    }
    auto &state = cached->get();
    if (state.stage != Analysis::Stage::Ownership) {
      getOperation().emitError("schedule-plan-native-executable-nodes requires "
                               "native pipeline phase Ownership");
      return signalPassFailure();
    }
    if (failed(state.planExecutableNodes()))
      return signalPassFailure();
    state.stage = Analysis::Stage::ExecutableNodes;
    markAnalysesPreserved<Analysis>();
  }
};

class PlanNativeStatePass final
    : public impl::PlanNativeStatePassBase<PlanNativeStatePass> {
  void runOnOperation() override {
    using Analysis = detail::NativePipelineAnalysis;
    auto cached = getCachedAnalysis<Analysis>();
    if (!cached) {
      getOperation().emitError("schedule-plan-native-state requires the native "
                               "preparation pipeline analysis");
      return signalPassFailure();
    }
    auto &state = cached->get();
    if (state.stage != Analysis::Stage::Inputs) {
      getOperation().emitError(
          "schedule-plan-native-state requires native pipeline phase Inputs");
      return signalPassFailure();
    }
    if (failed(state.planState()))
      return signalPassFailure();
    state.stage = Analysis::Stage::State;
    markAnalysesPreserved<Analysis>();
  }
};
class PlanNativeActorsPass final
    : public impl::PlanNativeActorsPassBase<PlanNativeActorsPass> {
  void runOnOperation() override {
    using Analysis = detail::NativePipelineAnalysis;
    auto cached = getCachedAnalysis<Analysis>();
    if (!cached) {
      if (!native::has<native::FrameCheckpoint>(getOperation())) {
        getOperation().emitError(
            "schedule-plan-native-actors requires the "
            "native preparation pipeline analysis or frame checkpoint");
        return signalPassFailure();
      }
      if (failed(getAnalysis<Analysis>().restoreFrames()))
        return signalPassFailure();
      cached = getCachedAnalysis<Analysis>();
    }
    auto &state = cached->get();
    if (state.stage != Analysis::Stage::Frames) {
      getOperation().emitError(
          "schedule-plan-native-actors requires native pipeline phase Frames");
      return signalPassFailure();
    }
    if (failed(state.planActors()))
      return signalPassFailure();
    // The replay certificate describes the pre-specialization boundary.
    native::remove<native::FrameCheckpoint>(getOperation());
    for (const auto &[function, frame] : state.analyses)
      native::remove<native::FrameInputs>(function);
    state.stage = Analysis::Stage::Actors;
    markAnalysesPreserved<Analysis>();
  }
};
class PlanNativeSchedulePass final
    : public impl::PlanNativeSchedulePassBase<PlanNativeSchedulePass> {
  void runOnOperation() override {
    using Analysis = detail::NativePipelineAnalysis;
    auto cached = getCachedAnalysis<Analysis>();
    if (!cached) {
      getOperation().emitError("convert-simulation-to-native-schedule requires "
                               "the native preparation pipeline analysis");
      return signalPassFailure();
    }
    auto &state = cached->get();
    if (state.stage != Analysis::Stage::Captures) {
      getOperation().emitError("convert-simulation-to-native-schedule requires "
                               "native pipeline phase Captures");
      return signalPassFailure();
    }
    if (failed(state.planSchedule()))
      return signalPassFailure();
    state.stage = Analysis::Stage::Schedule;
    markAnalysesPreserved<Analysis>();
  }
};
class PlanNativeEvalOwnershipPass final
    : public impl::PlanNativeEvalOwnershipPassBase<
          PlanNativeEvalOwnershipPass> {
  void runOnOperation() override {
    using Analysis = detail::NativePipelineAnalysis;
    auto cached = getCachedAnalysis<Analysis>();
    if (!cached) {
      getOperation().emitError("schedule-plan-native-eval-ownership requires "
                               "the native preparation pipeline analysis");
      return signalPassFailure();
    }
    auto &state = cached->get();
    if (state.stage != Analysis::Stage::Fragments) {
      getOperation().emitError("schedule-plan-native-eval-ownership requires "
                               "native pipeline phase Fragments");
      return signalPassFailure();
    }
    if (failed(state.planOwnership()))
      return signalPassFailure();
    state.stage = Analysis::Stage::Ownership;
    markAnalysesPreserved<Analysis>();
  }
};
class ResolveNativeEvalSchedulePass final
    : public impl::ResolveNativeEvalSchedulePassBase<
          ResolveNativeEvalSchedulePass> {
public:
  ResolveNativeEvalSchedulePass() = default;
  explicit ResolveNativeEvalSchedulePass(detail::NativeRankTrial &trial)
      : trial(&trial) {}

private:
  detail::NativeRankTrial *trial = nullptr;
  void runOnOperation() override {
    using Analysis = detail::NativePipelineAnalysis;
    auto cached = getCachedAnalysis<Analysis>();
    if (!cached) {
      getOperation().emitError("schedule-resolve-native-eval requires the "
                               "native preparation pipeline analysis");
      return signalPassFailure();
    }
    auto &state = cached->get();
    if (state.stage != Analysis::Stage::ExecutableNodes) {
      getOperation().emitError("schedule-resolve-native-eval requires native "
                               "pipeline phase ExecutableNodes");
      return signalPassFailure();
    }
    if (failed(state.resolveEval(trial)))
      return signalPassFailure();
    state.stage = Analysis::Stage::Resolved;
    markAnalysesPreserved<Analysis>();
  }
};

class AdmitNativeStartedOwnersPass final
    : public impl::AdmitNativeStartedOwnersPassBase<
          AdmitNativeStartedOwnersPass> {
  void runOnOperation() override {
    using Analysis = detail::NativePipelineAnalysis;
    auto cached = getCachedAnalysis<Analysis>();
    if (!cached) {
      getOperation().emitError("schedule-admit-native-started-owners requires "
                               "the native preparation pipeline analysis");
      return signalPassFailure();
    }
    auto &state = cached->get();
    if (state.stage != Analysis::Stage::Resolved) {
      getOperation().emitError("schedule-admit-native-started-owners requires "
                               "native pipeline phase Resolved");
      return signalPassFailure();
    }
    if (failed(state.admitStartedOwners()))
      return signalPassFailure();
    markAnalysesPreserved<Analysis>();
  }
};
} // namespace
std::unique_ptr<mlir::Pass>
detail::createTrialResolveNativeEvalSchedulePass(NativeRankTrial &trial) {
  return std::make_unique<ResolveNativeEvalSchedulePass>(trial);
}
} // namespace talos
