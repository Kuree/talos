//===- SimulationAOTPlanning.cpp - Native AOT plan derivation -----------===//

#include "../SimulationToLLVMCoroutine/SimulationAOTPlanning.h"
#include "../SimulationToLLVMCoroutine/SimulationToLLVMCoroutinePrivate.h"
#include "talos/Dialect/Native/FallbackReport.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"

#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Interfaces/ViewLikeInterface.h"
#include "talos/Analysis/ClockInferenceAnalysis.h"
#include "talos/Analysis/MonitorWatchAnalysis.h"
#include "talos/Analysis/PeriodicClock.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/SimulationScheduleAnalysis.h"
#include "talos/Analysis/WaitStabilityAnalysis.h"
#include "talos/Analysis/WaiterLoadAnalysis.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/StableHandle.h"
#include "llvm/ADT/SmallPtrSet.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <map>
#include <memory>

using namespace mlir;

namespace talos::detail {

FailureOr<SmallVector<NativePeriodicClock>> buildNativePeriodicClockPlan(
    ModuleOp module, const NativeStateLayout &stateLayout,
    const DenseMap<Operation *, uint32_t> &actorSlots) {
  SmallVector<NativePeriodicClock> clocks;
  // Dump operations may be in an untaken plusarg-controlled branch. Keep the
  // periodic plan: while waveform collection is active the generated loop ends
  // each slot in the runtime's postponed hook (IEEE 1800-2023 21.7).
  WalkResult result = sim::forEachDesignOp(module, [&](sim::SimFuncOp
                                                           function) {
    auto actor = actorSlots.find(function.getOperation());
    if (actor == actorSlots.end() || function.isExternal() ||
        function.getBody().empty())
      return WalkResult::advance();

    auto clock = analysis::matchClockToggle(function);
    if (!clock)
      return WalkResult::advance();
    auto delay = clock->delay;
    auto bit = analysis::getPhysicalBit(function, clock->store.getReference(),
                                        stateLayout);
    if (!bit)
      return WalkResult::advance();
    auto site = delay.getSiteAttr();
    if (!site || site.getId() == 0)
      return delay.emitOpError("periodic clock wait has no continuation ID"),
             WalkResult::interrupt();
    clocks.push_back(NativePeriodicClock::get(
        module.getContext(), actor->second, site.getId(), bit->first,
        bit->second, clock->highTime, clock->lowTime, clock->coveragePoints));
    return WalkResult::advance();
  });
  if (result.wasInterrupted())
    return failure();
  llvm::sort(clocks, [](const NativePeriodicClock &lhs,
                        const NativePeriodicClock &rhs) {
    return std::tuple{lhs.getHighTime() + lhs.getLowTime(),
                      lhs.getStaticState(), lhs.getBitOffset(),
                      lhs.getActorSlot()} <
           std::tuple{rhs.getHighTime() + rhs.getLowTime(),
                      rhs.getStaticState(), rhs.getBitOffset(),
                      rhs.getActorSlot()};
  });
  // Several processes may assign one variable (IEEE 1800-2023 6.5). None of
  // them is then the clock of the bit: each inverts what the others leave, so
  // that all stay with the ordinary scheduler.
  DenseMap<std::pair<uint32_t, uint64_t>, unsigned> writers;
  for (const NativePeriodicClock &clock : clocks)
    ++writers[{clock.getStaticState(), clock.getBitOffset()}];
  llvm::erase_if(clocks, [&](const NativePeriodicClock &clock) {
    return writers.lookup({clock.getStaticState(), clock.getBitOffset()}) != 1;
  });
  return clocks;
}

analysis::ClockInferenceResult
buildNativeClockInferencePlan(ModuleOp module, const NativeStateLayout &layout,
                              const DenseMap<Operation *, uint32_t> &actorSlots,
                              ArrayRef<NativePeriodicClock> clocks) {
  SmallVector<analysis::PeriodicClockSeed> seeds;
  for (const auto &clock : clocks) {
    auto actor = llvm::find_if(actorSlots, [&](const auto &entry) {
      return entry.second == clock.getActorSlot();
    });
    if (actor != actorSlots.end())
      seeds.push_back({{clock.getStaticState(), clock.getBitOffset()},
                       actor->first,
                       clock.getHighTime() + clock.getLowTime()});
  }
  analysis::ClockInferenceAnalysis inference(module, layout, seeds);
  llvm::DenseSet<analysis::ClockBit> periodic;
  for (const auto &[bit, fact] : inference.getResult().waveforms)
    if (fact.hasTickBound())
      periodic.insert(bit);
  if (native::has<native::DebugTiming>(module))
    llvm::errs() << "talos periodic signal proof: clocks=" << clocks.size()
                 << " copies=" << inference.getCopyCount()
                 << " cadence-outputs=" << inference.getCadenceCount()
                 << " periodic-bits=" << periodic.size()
                 << " exclusive-after-startup="
                 << inference.getResult().exclusiveAfterStartup.size() << '\n';
  return inference.getResult();
}

FailureOr<SmallVector<NativePeriodicAlias>>
buildNativePeriodicAliasPlan(ModuleOp module,
                             const NativeStateLayout &stateLayout,
                             const DenseMap<Operation *, uint32_t> &actorSlots,
                             ArrayRef<NativePeriodicClock> periodicClocks) {
  SmallVector<NativePeriodicAlias> aliases;
  if (periodicClocks.empty())
    return aliases;

  auto descriptorFor = [](sim::SimFuncOp function, Value value,
                          sim::CaptureKind kind) -> std::optional<uint64_t> {
    if (auto argument = dyn_cast<BlockArgument>(value)) {
      if (argument.getOwner() != &function.getBody().front())
        return std::nullopt;
      auto descriptor = function.getArgAttrOfType<IntegerAttr>(
          argument.getArgNumber(), sim::metadata::DescriptorId::getNameStr());
      // The plan copies whole nets and drivers. A part of a variable has the
      // handle of its own bits.
      if (descriptor && (kind == sim::CaptureKind::Storage ||
                         !function.getArgAttr(
                             argument.getArgNumber(),
                             sim::metadata::DescriptorRootType::getNameStr())))
        return descriptor.getValue().getZExtValue();
      return std::nullopt;
    }
    if (kind == sim::CaptureKind::Storage)
      if (auto lookup = value.getDefiningOp<sim::SimContextStorageOp>())
        return lookup.getId();
    if (kind == sim::CaptureKind::Net)
      if (auto lookup = value.getDefiningOp<sim::SimContextNetOp>())
        return lookup.getId();
    if (kind == sim::CaptureKind::Driver)
      if (auto lookup = value.getDefiningOp<sim::SimContextDriverOp>())
        return lookup.getId();
    return std::nullopt;
  };
  auto decodeStaticRoot = [&](uint64_t handle) -> std::optional<uint32_t> {
    talos_rt_stable_handle_v1 decoded{};
    if (!talos_rt_stable_handle_decode(handle, &decoded) ||
        decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC || decoded.offset != 0)
      return std::nullopt;
    return decoded.id;
  };

  // A closed read model retains the original copy actors and distinct
  // storage. Only the prepared shared clock loop projects these single-bit
  // copies (4.7, 4.9.1). A watch on the clock or any projected copy restores
  // the original source schedule before the next edge (4.10, 38.36.1).
  bool readable = stateLayout.directSubscriberReads &&
                  !stateLayout.retainContinuousHistory &&
                  schedule::has<schedule::Field::EvalRuntimeCalendar>(module) &&
                  native::has<native::ReadableEvalState>(module) &&
                  native::has<native::ClosedExecutable>(module);
  auto canProject = [&](uint32_t state) {
    return stateLayout.guardedHandles.contains(state)
               ? readable
               : stateLayout.directHandles.contains(state);
  };
  DenseMap<uint64_t, const NativeStateLayout::Driver *> drivers;
  DenseMap<uint64_t, unsigned> driverCounts;
  for (const auto &driver : stateLayout.driverLayouts) {
    drivers.try_emplace(driver.id, &driver);
    ++driverCounts[driver.netId];
  }
  DenseMap<uint64_t, const NativeStateLayout::Net *> nets;
  for (const auto &net : stateLayout.netLayouts)
    nets.try_emplace(net.id, &net);
  auto hasOneComponentDriver = [&](uint64_t net, uint64_t bit) {
    if (stateLayout.hasPassSwitch)
      return false;
    auto ranges = stateLayout.connectedExclusiveDriverRanges.find(net);
    return ranges != stateLayout.connectedExclusiveDriverRanges.end() &&
           llvm::any_of(ranges->second, [&](const auto &range) {
             return range.first <= bit && bit < range.second;
           });
  };
  auto exclusiveComponentBit = [&](uint64_t net, uint64_t bit) {
    return readable && hasOneComponentDriver(net, bit);
  };
  std::unique_ptr<analysis::ClockInferenceAnalysis> copyProof;
  WalkResult walked = sim::forEachDesignOp(module, [&](sim::SimFuncOp
                                                           function) {
    auto actor = actorSlots.find(function.getOperation());
    if (actor == actorSlots.end() || function.isExternal() ||
        function.getBody().empty())
      return WalkResult::advance();

    SmallVector<Operation *> loads;
    SmallVector<sim::SimDriverDriveOp> drives;
    SmallVector<sim::SimRefStoreOp> stores;
    SmallVector<sim::SimSuspendChangeOp> waits;
    bool unsupported = false;
    function.walk([&](Operation *operation) {
      if (operation == function.getOperation())
        return;
      if (isa<sim::SimRefLoadOp, sim::SimNetReadOp>(operation))
        loads.push_back(operation);
      else if (auto drive = dyn_cast<sim::SimDriverDriveOp>(operation))
        drives.push_back(drive);
      else if (auto store = dyn_cast<sim::SimRefStoreOp>(operation))
        stores.push_back(store);
      else if (auto wait = dyn_cast<sim::SimSuspendChangeOp>(operation))
        waits.push_back(wait);
      else if (!isa<sim::SimContextStorageOp, sim::SimContextDriverOp,
                    sim::SimContextNetOp, sim::SimRefSubelementOp,
                    sim::SimLogicFromBitsOp, cf::BranchOp>(operation))
        unsupported = true;
    });
    if (unsupported || loads.size() != 1 ||
        drives.size() + stores.size() != 1 || waits.size() != 1)
      return WalkResult::advance();

    Operation *load = loads.front();
    sim::SimDriverDriveOp drive =
        drives.empty() ? sim::SimDriverDriveOp{} : drives.front();
    sim::SimRefStoreOp store =
        stores.empty() ? sim::SimRefStoreOp{} : stores.front();
    Operation *publication =
        drive ? drive.getOperation() : store.getOperation();
    Value published = drive ? drive.getValue() : store.getValue();
    if (auto conversion = published.getDefiningOp<sim::SimLogicFromBitsOp>())
      published = conversion.getInput();
    sim::SimSuspendChangeOp wait = waits.front();
    if (::talos::schedule::has<schedule::metadata::ownUpdatesIgnoredWait>(wait))
      return WalkResult::advance();
    bool sourceNet = isa<sim::SimNetReadOp>(load);
    Value sourceReference =
        sourceNet ? Value(cast<sim::SimNetReadOp>(load).getNet())
                  : Value(cast<sim::SimRefLoadOp>(load).getReference());
    Value loadedReference = sourceReference;
    uint64_t sourceLocalBitOffset = 0;
    while (auto view =
               sourceReference.getDefiningOp<sim::SimRefSubelementOp>()) {
      Type type =
          cast<sim::RefType>(view.getInput().getType()).getElementType();
      for (int64_t index : view.getIndices()) {
        if (index < 0) {
          unsupported = true;
          break;
        }
        auto child = sim::getAggregateProvenanceSubelement(
            type, static_cast<unsigned>(index));
        if (!child || child->first > UINT64_MAX - sourceLocalBitOffset) {
          unsupported = true;
          break;
        }
        sourceLocalBitOffset += child->first;
        type = sim::getAggregateElementType(type, static_cast<unsigned>(index));
      }
      if (unsupported)
        break;
      sourceReference = view.getInput();
    }
    if (auto argument = dyn_cast<BlockArgument>(sourceReference)) {
      if (argument.getOwner() != &function.getBody().front())
        return WalkResult::advance();
      if (auto low = function.getArgAttrOfType<IntegerAttr>(
              argument.getArgNumber(),
              sim::metadata::DescriptorLow::getNameStr())) {
        if (low.getValue().isNegative() ||
            low.getValue().getActiveBits() > 64 ||
            low.getUInt() > UINT64_MAX - sourceLocalBitOffset)
          return WalkResult::advance();
        sourceLocalBitOffset += low.getUInt();
      }
    }
    if (unsupported || load->getBlock() != publication->getBlock() ||
        load->getBlock() != wait->getBlock() ||
        published != load->getResult(0) ||
        nativeStateWidth(published.getType()) != 1 ||
        (wait.getWatched() != loadedReference &&
         wait.getWatched() != sourceReference) ||
        wait.getContinuation() != wait->getBlock() ||
        !wait.getContinuationOperands().empty())
      return WalkResult::advance();

    std::optional<uint64_t> sourceDescriptor = descriptorFor(
        function, sourceReference,
        sourceNet ? sim::CaptureKind::Net : sim::CaptureKind::Storage);
    if (!sourceDescriptor)
      return WalkResult::advance();
    const auto &sourceHandles =
        sourceNet ? stateLayout.nets : stateLayout.storage;
    const auto &sourceOffsets =
        sourceNet ? stateLayout.netOffsets : stateLayout.storageOffsets;
    auto sourceHandle = sourceHandles.find(*sourceDescriptor);
    auto sourceRootOffset = sourceOffsets.find(*sourceDescriptor);
    if (sourceHandle == sourceHandles.end() ||
        sourceRootOffset == sourceOffsets.end() ||
        sourceLocalBitOffset > UINT64_MAX - sourceRootOffset->second)
      return WalkResult::advance();
    std::optional<uint32_t> sourceStatic =
        decodeStaticRoot(sourceHandle->second);
    auto site = wait.getSiteAttr();
    if (!sourceStatic || !site || site.getId() == 0)
      return WalkResult::advance();
    analysis::ClockBit sourceBit{*sourceStatic, sourceRootOffset->second +
                                                    sourceLocalBitOffset};
    auto isExclusiveCopy = [&](analysis::ClockBit target) {
      if (!copyProof)
        copyProof = std::make_unique<analysis::ClockInferenceAnalysis>(
            module, stateLayout, ArrayRef<analysis::PeriodicClockSeed>{});
      auto source = copyProof->getCopySource(target);
      return source && !source->inverted && source->bit == sourceBit;
    };
    if (store) {
      auto targetDescriptor = descriptorFor(function, store.getReference(),
                                            sim::CaptureKind::Storage);
      if (!targetDescriptor)
        return WalkResult::advance();
      auto handle = stateLayout.storage.find(*targetDescriptor);
      auto offset = stateLayout.storageOffsets.find(*targetDescriptor);
      if (handle == stateLayout.storage.end() ||
          offset == stateLayout.storageOffsets.end())
        return WalkResult::advance();
      auto target = decodeStaticRoot(handle->second);
      const auto *bound = target ? stateLayout.findBound(*target) : nullptr;
      // IEEE 1800-2023 4.3, 4.9.1, 9.4.2: a private, single-writer variable
      // copy has the same edge ordering as the wire tree. Its target is its
      // only canonical plane. Equal driver/target offsets encode that no extra
      // contribution needs reconstruction. Do not turn a slice or externally
      // writable variable into a whole-root clock projection.
      if (!target || !bound || bound->width != 1 ||
          !canProject(*sourceStatic) || !canProject(*target) ||
          !isExclusiveCopy({*target, offset->second}))
        return WalkResult::advance();
      aliases.push_back(NativePeriodicAlias::get(
          module.getContext(), *sourceStatic, actor->second, site.getId(),
          *target, sourceBit.second, offset->second, offset->second));
      return WalkResult::advance();
    }
    auto driverDescriptor =
        descriptorFor(function, drive.getDriver(), sim::CaptureKind::Driver);
    if (!driverDescriptor)
      return WalkResult::advance();
    auto driverOffset = stateLayout.driverOffsets.find(*driverDescriptor);
    const auto *driver = drivers.lookup(*driverDescriptor);
    if (driverOffset == stateLayout.driverOffsets.end() || !driver ||
        driver->width != 1 || driver->drivenLow != 0 ||
        driver->drivenWidth != 1)
      return WalkResult::advance();
    // The alias copies four-state planes without resolution. That is only an
    // identity when neither known polarity is replaced by high impedance.
    if (driver->strength0 == sim::Strength::HighZ ||
        driver->strength1 == sim::Strength::HighZ)
      return WalkResult::advance();
    // Directly updating a resolved net is equivalent to the drive only for a
    // one-bit net with this exact single driver.  This is the semantic fact an
    // effect summary cannot establish: the SSA body above additionally proves
    // that both value and unknown planes are copied unchanged.
    if (driverCounts.lookup(driver->netId) != 1)
      return WalkResult::advance();
    const auto *net = nets.lookup(driver->netId);
    auto netHandle = stateLayout.nets.find(driver->netId);
    auto netOffset = stateLayout.netOffsets.find(driver->netId);
    if (!net || net->width != 1 || netHandle == stateLayout.nets.end() ||
        netOffset == stateLayout.netOffsets.end())
      return WalkResult::advance();
    std::optional<uint32_t> targetStatic = decodeStaticRoot(netHandle->second);
    // A single driver declaration does not establish a single writer: another
    // process can write the same contribution. Check the physical write set
    // for storage-to-net links too, including the root of a transitive tree.
    if (!targetStatic || !isExclusiveCopy({*targetStatic, netOffset->second}))
      return WalkResult::advance();

    bool connectedTarget =
        stateLayout.connectivityCanonical.count({driver->netId, 0});
    // A known resolved value reconstructs the private contribution only
    // on a plain, undelayed wire with one contributor. A pull, charge,
    // switch or another driver can establish the resolved bit on its own.
    bool exclusiveTarget =
        stateLayout.isolatedSingleDriverNets.contains(driver->netId) ||
        exclusiveComponentBit(driver->netId, 0);
    if (readable && !exclusiveTarget)
      return WalkResult::advance();
    if (sourceNet) {
      // A read client cannot override the contribution. A physically bounded
      // driver on this exclusive, one-bit net is enough for the prepared
      // projection; ordinary driver accesses retain their existing guards.
      const auto *contribution = stateLayout.findBound(driver->handleID);
      bool fixedReadDriver = readable && contribution &&
                             contribution->width == 1 &&
                             contribution->offset == driverOffset->second;
      // The one strong contributor to a plain, undelayed collapsed wire
      // determines every member (6.6.1, 23.3.3.7). Retain the ordinary
      // source actor when either contribution is unresolved.
      if ((!stateLayout.isolatedSingleDriverNets.contains(*sourceDescriptor) &&
           !exclusiveComponentBit(*sourceDescriptor, sourceLocalBitOffset)) ||
          !exclusiveTarget || !canProject(*sourceStatic) ||
          !canProject(*targetStatic) ||
          (!canProject(driver->handleID) && !fixedReadDriver))
        return WalkResult::advance();
    }

    // A single drive updates all declarations in its collapsed component.
    // Keep their distinct storage, fanout rows, and lookup identities. Bind
    // the contribution once on the driving declaration. A component that cannot
    // be projected as a whole keeps its forwarding actor: a waiter on a member
    // left out would miss every edge (23.3.3.7).
    if (connectedTarget) {
      if (!hasOneComponentDriver(driver->netId, 0))
        return WalkResult::advance();
      auto canonical =
          stateLayout.connectivityCanonical.lookup({driver->netId, 0});
      auto members = stateLayout.connectivityComponents.find(canonical);
      if (members == stateLayout.connectivityComponents.end())
        return WalkResult::advance();
      size_t before = aliases.size();
      for (auto member : members->second) {
        auto handle = stateLayout.nets.find(member.net);
        auto offset = stateLayout.netOffsets.find(member.net);
        auto id = handle == stateLayout.nets.end()
                      ? std::nullopt
                      : decodeStaticRoot(handle->second);
        if (!id || !canProject(*id) || offset == stateLayout.netOffsets.end() ||
            member.offset > UINT64_MAX - offset->second) {
          aliases.resize(before);
          return WalkResult::advance();
        }
        uint64_t targetBit = offset->second + member.offset;
        uint64_t contribution =
            member.net == driver->netId ? driverOffset->second : targetBit;
        aliases.push_back(NativePeriodicAlias::get(
            module.getContext(), *sourceStatic, actor->second, site.getId(),
            *id, sourceBit.second, targetBit, contribution));
      }
    } else {
      aliases.push_back(NativePeriodicAlias::get(
          module.getContext(), *sourceStatic, actor->second, site.getId(),
          *targetStatic, sourceBit.second, netOffset->second,
          driverOffset->second));
    }
    return WalkResult::advance();
  });
  if (walked.wasInterrupted())
    return failure();
  // Close only over forwarding bodies admitted above. A merely periodic
  // waveform is insufficient: skipping an unsupported intermediate writer
  // could expose its old value to a downstream clock consumer. Normalize the
  // admitted tree to its calendar root so the existing loop and checkpoint
  // reconstruction update every projection directly from that root.
  DenseMap<analysis::ClockBit, SmallVector<unsigned>> consumers;
  for (auto [index, alias] : llvm::enumerate(aliases))
    consumers[{alias.getSourceStaticState(), alias.getSourceBitOffset()}]
        .push_back(index);
  DenseMap<analysis::ClockBit, analysis::ClockBit> roots;
  SmallVector<analysis::ClockBit> worklist;
  for (const auto &clock : periodicClocks) {
    analysis::ClockBit bit{clock.getStaticState(), clock.getBitOffset()};
    // The generated loop projects only its own toggles. A second writer
    // needs the real forwarding actor even while the loop owns the clock.
    if (!stateLayout.clockFacts.exclusiveAfterStartup.contains(bit))
      continue;
    roots.try_emplace(bit, bit);
    worklist.push_back(bit);
  }
  SmallVector<NativePeriodicAlias> reachable;
  for (size_t cursor = 0; cursor < worklist.size(); ++cursor) {
    auto source = worklist[cursor];
    auto root = roots.lookup(source);
    for (unsigned index : consumers[source]) {
      auto alias = aliases[index];
      analysis::ClockBit target{alias.getTargetStaticState(),
                                alias.getTargetBitOffset()};
      if (!roots.try_emplace(target, root).second)
        continue;
      reachable.push_back(NativePeriodicAlias::get(
          module.getContext(), root.first, alias.getForwardingActorSlot(),
          alias.getForwardingContinuation(), alias.getTargetStaticState(),
          root.second, alias.getTargetBitOffset(), alias.getDriverBitOffset()));
      worklist.push_back(target);
    }
  }
  aliases = std::move(reachable);
  if (native::has<native::DebugTiming>(module))
    llvm::errs() << "talos periodic forwarding: aliases=" << aliases.size()
                 << '\n';
  llvm::sort(aliases, [](const NativePeriodicAlias &lhs,
                         const NativePeriodicAlias &rhs) {
    return std::tuple(lhs.getSourceStaticState(), lhs.getSourceBitOffset(),
                      lhs.getForwardingActorSlot(),
                      lhs.getForwardingContinuation(),
                      lhs.getTargetStaticState()) <
           std::tuple(rhs.getSourceStaticState(), rhs.getSourceBitOffset(),
                      rhs.getForwardingActorSlot(),
                      rhs.getForwardingContinuation(),
                      rhs.getTargetStaticState());
  });
  aliases.erase(std::unique(aliases.begin(), aliases.end(),
                            [](const auto &lhs, const auto &rhs) {
                              return lhs.getSourceStaticState() ==
                                         rhs.getSourceStaticState() &&
                                     lhs.getSourceBitOffset() ==
                                         rhs.getSourceBitOffset() &&
                                     lhs.getForwardingActorSlot() ==
                                         rhs.getForwardingActorSlot() &&
                                     lhs.getForwardingContinuation() ==
                                         rhs.getForwardingContinuation() &&
                                     lhs.getTargetStaticState() ==
                                         rhs.getTargetStaticState();
                            }),
                aliases.end());
  return aliases;
}

bool writesNativeRoot(schedule::ComputeEffectAttr effect) {
  using Kind = schedule::ComputeEffectKind;
  using Resource = schedule::ComputeResourceKind;
  return (effect.getEffect() == Kind::Write ||
          effect.getEffect() == Kind::Drive ||
          effect.getEffect() == Kind::NBA) &&
         (effect.getResource() == Resource::Storage ||
          effect.getResource() == Resource::Net ||
          effect.getResource() == Resource::Unknown);
}

bool writesUnknownNativeRoot(ArrayAttr effects) {
  return llvm::any_of(effects.getAsRange<schedule::ComputeEffectAttr>(),
                      [](schedule::ComputeEffectAttr effect) {
                        return writesNativeRoot(effect) &&
                               effect.getTarget() !=
                                   schedule::ComputeTargetKind::Descriptor;
                      });
}

talos_rt_static_actor_root
makeActorWriteRow(uint32_t actorSlot, uint32_t state, uint32_t flags,
                  const NativeStateLayout &layout,
                  schedule::ComputeEffectAttr effect) {
  const auto *root = layout.findBound(state);
  assert(root && "an actor-root row names a root of the layout");
  assert((flags & TALOS_RT_STATIC_ROOT_WRITE) && "only a write has a range");
  if (effect && !effect.getDynamic() && effect.getWidth() &&
      effect.getLow() <= root->width &&
      effect.getWidth() <= root->width - effect.getLow())
    return {actorSlot, state, flags, 0, effect.getLow(), effect.getWidth()};
  return {actorSlot, state, flags, 0, 0, root->width};
}

void joinActorRootRows(SmallVectorImpl<talos_rt_static_actor_root> &rows) {
  auto key = [](const talos_rt_static_actor_root &row) {
    return std::tuple{row.actor_slot, row.static_state, row.flags};
  };
  llvm::sort(rows, [&](const auto &lhs, const auto &rhs) {
    return std::tuple_cat(key(lhs), std::tuple{lhs.low_bit, lhs.bit_width}) <
           std::tuple_cat(key(rhs), std::tuple{rhs.low_bit, rhs.bit_width});
  });
  size_t count = 0;
  for (const talos_rt_static_actor_root &row : rows) {
    talos_rt_static_actor_root *last = count ? &rows[count - 1] : nullptr;
    if (last && key(*last) == key(row) &&
        row.low_bit <= last->low_bit + last->bit_width)
      last->bit_width = std::max(last->bit_width,
                                 row.low_bit + row.bit_width - last->low_bit);
    else
      rows[count++] = row;
  }
  rows.truncate(count);
}

FailureOr<SmallVector<talos_rt_static_actor_root>>
buildNativeStaticActorRootPlan(
    ModuleOp module, const NativeStateLayout &stateLayout,
    const DenseMap<Operation *, uint32_t> &actorSlots,
    const DenseSet<uint64_t> &checkpointOnlyActors,
    const analysis::SimulationVPIAnalysis &vpi,
    SmallVectorImpl<uint32_t> &unscopedActors) {
  SmallVector<talos_rt_static_actor_root> plan;
  sim::SimDesignOp design;
  sim::forEachDesignOp(module,
                       [&](sim::SimDesignOp candidate) { design = candidate; });
  auto specialization =
      design ? ::talos::schedule::get<schedule::metadata::staticSpecialization>(
                   design)
             : schedule::StaticSpecializationAttr{};
  if (!design || (!specialization && !vpi.requiresPublicationGuards()))
    return plan;
  SymbolTable symbols(design);
  // The bits of each storage that an actor writes, from its summary. An actor
  // with a write of unknown target may write every bit (a null effect).
  DenseMap<std::pair<Operation *, uint64_t>,
           SmallVector<schedule::ComputeEffectAttr, 1>>
      storageWrites;
  if (specialization)
    for (const auto &[operation, slot] : actorSlots) {
      auto function = dyn_cast<sim::SimFuncOp>(operation);
      ArrayAttr effects = function ? function.getEffectSummaryAttr() : nullptr;
      if (!effects || writesUnknownNativeRoot(effects))
        continue;
      for (auto effect : effects.getAsRange<schedule::ComputeEffectAttr>())
        if (writesNativeRoot(effect) &&
            effect.getResource() == schedule::ComputeResourceKind::Storage)
          storageWrites[{operation, effect.getDescriptor()}].push_back(effect);
    }
  for (Attribute attribute : specialization
                                 ? specialization.getActorRoots().getValue()
                                 : ArrayRef<Attribute>{}) {
    auto dependency = dyn_cast<schedule::StaticActorRootAttr>(attribute);
    if (!dependency)
      return module.emitError("invalid static actor/root dependency"),
             failure();
    sim::SimFuncOp function =
        symbols.lookup<sim::SimFuncOp>(dependency.getFunction().getValue());
    auto actor =
        function ? actorSlots.find(function.getOperation()) : actorSlots.end();
    if (!function || actor == actorSlots.end())
      continue;
    IntegerAttr codeUnit = function.getCodeUnitIdAttr();
    // IEEE 1800-2017 Clauses 31.7 and 31.9.1 require these exact source
    // publications to pass through a runtime checkpoint. Do not attribute a
    // checkpoint-owned write to the runtime-free direct actor when certifying
    // generated primary reads.
    if (codeUnit && checkpointOnlyActors.contains(codeUnit.getUInt()))
      continue;
    auto handle = stateLayout.storage.find(dependency.getDescriptor());
    if (handle == stateLayout.storage.end())
      return module.emitError(
                 "static actor/root dependency references unknown storage"),
             failure();
    talos_rt_stable_handle_v1 decoded{};
    if (!talos_rt_stable_handle_decode(handle->second, &decoded) ||
        decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC || decoded.offset != 0)
      return module.emitError(
                 "static actor/root dependency has an invalid native handle"),
             failure();
    uint32_t flags = (dependency.getRead() ? TALOS_RT_STATIC_ROOT_READ : 0) |
                     (dependency.getWrite() ? TALOS_RT_STATIC_ROOT_WRITE : 0);
    if (flags == 0)
      continue;
    if (!dependency.getWrite()) {
      plan.push_back({actor->second, decoded.id, flags, 0, 0, 0});
      continue;
    }
    auto written = storageWrites.find(
        {function.getOperation(), dependency.getDescriptor()});
    if (written == storageWrites.end())
      plan.push_back(
          makeActorWriteRow(actor->second, decoded.id, flags, stateLayout));
    else
      for (schedule::ComputeEffectAttr effect : written->second)
        plan.push_back(makeActorWriteRow(actor->second, decoded.id, flags,
                                         stateLayout, effect));
  }
  if (vpi.requiresPublicationGuards()) {
    // IEEE 1800-2023 38.34, 10.6.2: mutation routing depends on the whole
    // logical root, including dynamic selections and net driver state. The
    // constant-access specialization table alone cannot certify that cone.
    // Compute opaque call closures once. Several thousand source actors can
    // call the same helper. Rewalking each reachable body per actor makes
    // this proof quadratic even when the generated table is small.
    const bool writersOnly = !vpi.allowsWrite();
    DenseMap<Operation *, SmallVector<Operation *, 2>> callers;
    DenseMap<Operation *, SmallVector<Operation *, 2>> callees;
    // A function is opaque when some effect of its call closure has no
    // static root, and write-opaque when some such effect is a write. Range
    // sync needs only an actor's writes (NativeRangeSync.h): an actor whose
    // reads alone are unknown still declares complete WRITE rows.
    DenseSet<Operation *> opaque, writeOpaque;
    SmallVector<std::pair<Operation *, bool>> work;
    auto markOpaque = [&](Operation *function, bool writes = true) {
      bool added = opaque.insert(function).second;
      bool addedWrite = writes && writeOpaque.insert(function).second;
      if (added && !addedWrite)
        work.push_back({function, false});
      if (addedWrite)
        work.push_back({function, true});
    };
    // IEEE 1800-2023 6.6.1 and 28.12 (lrm-2023.txt:5342, 55675): the
    // drivers of a net combine into its value. A continuous assignment or
    // gate drives its net through a contribution of its own, which native
    // code stores beside the net in both planes before resolving. The net
    // summary names the resolved net only. The driver contributions a
    // function stores are static roots of its own: a driver resolved here,
    // or passed down a call from one. A driver of any other source leaves
    // the footprint open.
    DenseMap<Operation *, SmallVector<uint32_t, 2>> driverRoots;
    auto noteDriver = [&](sim::SimFuncOp function, Value driver) {
      Value source = driver;
      while (auto view = source.getDefiningOp<ViewLikeOpInterface>()) {
        if (!isa<sim::DriverType>(view.getViewSource().getType()))
          break;
        source = view.getViewSource();
      }
      std::optional<uint64_t> id = analysis::getNativeStaticDriverID(source);
      if (!id) {
        auto formal = dyn_cast<BlockArgument>(source);
        if (!formal || formal.getOwner() != &function.getBody().front())
          markOpaque(function);
        return;
      }
      auto handle = stateLayout.drivers.find(*id);
      talos_rt_stable_handle_v1 decoded{};
      if (handle == stateLayout.drivers.end() ||
          !talos_rt_stable_handle_decode(handle->second, &decoded) ||
          decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC ||
          decoded.offset != 0) {
        markOpaque(function);
        return;
      }
      driverRoots[function].push_back(decoded.id);
    };
    sim::forEachDesignOp(design, [&](sim::SimFuncOp function) {
      if (function.isExternal())
        markOpaque(function);
      function.walk([&](Operation *op) {
        StringRef name;
        if (auto call = dyn_cast<sim::SimCallOp>(op))
          name = call.getCallee();
        else if (auto call = dyn_cast<sim::SimTaskCallOp>(op))
          name = call.getCallee();
        // A spawned process drives its captures as an actor of its own; a
        // read or a slice drives nothing.
        bool drives =
            !isa<sim::SimSpawnOp, sim::SimDriverReadOp, ViewLikeOpInterface>(
                op);
        if (drives)
          for (Value operand : op->getOperands())
            if (isa<sim::DriverType>(operand.getType()))
              noteDriver(function, operand);
        if (!name.empty()) {
          if (auto callee = symbols.lookup<sim::SimFuncOp>(name)) {
            callers[callee].push_back(function);
            callees[function].push_back(callee);
          } else {
            markOpaque(function);
          }
          return;
        }
        if (isa<sim::SimRefLoadOp, sim::SimRefStoreOp, sim::SimRefAllocOp,
                sim::SimNBAEnqueueOp>(op))
          return;
        if (auto effects = dyn_cast<MemoryEffectOpInterface>(op)) {
          SmallVector<MemoryEffects::EffectInstance> instances;
          effects.getEffects(instances);
          for (const auto &effect : instances)
            if (isa<sim::StorageResource>(effect.getResource())) {
              if (isa<MemoryEffects::Write>(effect.getEffect())) {
                markOpaque(function);
                break;
              }
              if (!writersOnly && isa<MemoryEffects::Read>(effect.getEffect()))
                markOpaque(function, /*writes=*/false);
            }
        }
      });
    });
    while (!work.empty()) {
      auto [callee, writes] = work.pop_back_val();
      if (auto found = callers.find(callee); found != callers.end())
        for (Operation *caller : found->second)
          markOpaque(caller, writes);
    }
    for (const auto &[operation, slot] : actorSlots) {
      auto function = dyn_cast<sim::SimFuncOp>(operation);
      auto summary = function ? function.getEffectSummaryAttr() : ArrayAttr{};
      bool complete = summary && !opaque.contains(operation);
      bool writesComplete = summary && !writeOpaque.contains(operation);
      bool unknownWrite = summary && writesUnknownNativeRoot(summary);
      if (summary)
        for (auto effect : summary.getAsRange<schedule::ComputeEffectAttr>()) {
          const bool reads =
              effect.getEffect() == schedule::ComputeEffectKind::Read ||
              effect.getEffect() == schedule::ComputeEffectKind::Watch;
          const bool needsTarget = !writersOnly || !reads;
          if (effect.getResource() == schedule::ComputeResourceKind::Unknown) {
            complete &= !needsTarget;
            writesComplete &= reads;
            continue;
          }
          if (effect.getResource() != schedule::ComputeResourceKind::Storage &&
              effect.getResource() != schedule::ComputeResourceKind::Net)
            continue;
          if (effect.getTarget() != schedule::ComputeTargetKind::Descriptor) {
            complete &= !needsTarget;
            writesComplete &= reads;
            continue;
          }
          const auto &handles =
              effect.getResource() == schedule::ComputeResourceKind::Storage
                  ? stateLayout.storage
                  : stateLayout.nets;
          auto handle = handles.find(effect.getDescriptor());
          talos_rt_stable_handle_v1 decoded{};
          if (handle == handles.end() ||
              !talos_rt_stable_handle_decode(handle->second, &decoded) ||
              decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC ||
              decoded.offset != 0) {
            complete &= !needsTarget;
            writesComplete &= reads;
            continue;
          }
          uint32_t flags = 0;
          if (effect.getEffect() == schedule::ComputeEffectKind::Read ||
              effect.getEffect() == schedule::ComputeEffectKind::Watch)
            flags |= TALOS_RT_STATIC_ROOT_READ;
          if (effect.getEffect() == schedule::ComputeEffectKind::Write ||
              effect.getEffect() == schedule::ComputeEffectKind::Drive ||
              effect.getEffect() == schedule::ComputeEffectKind::NBA)
            flags |= TALOS_RT_STATIC_ROOT_WRITE;
          if (flags & TALOS_RT_STATIC_ROOT_WRITE)
            plan.push_back(makeActorWriteRow(
                slot, decoded.id, flags, stateLayout,
                unknownWrite ? schedule::ComputeEffectAttr{} : effect));
          else if (flags)
            plan.push_back({slot, decoded.id, flags, 0, 0, 0});
        }
      if (writesComplete) {
        SmallVector<Operation *> pending{operation};
        DenseSet<Operation *> visited{operation};
        while (!pending.empty()) {
          Operation *current = pending.pop_back_val();
          if (auto roots = driverRoots.find(current);
              roots != driverRoots.end())
            for (uint32_t root : roots->second)
              plan.push_back(makeActorWriteRow(
                  slot, root, TALOS_RT_STATIC_ROOT_WRITE, stateLayout));
          if (auto next = callees.find(current); next != callees.end())
            for (Operation *callee : next->second)
              if (visited.insert(callee).second)
                pending.push_back(callee);
        }
      }
      if (!complete)
        unscopedActors.push_back(slot);
      uint32_t scope =
          complete
              ? TALOS_RT_STATIC_ROOT_COMPLETE
              : TALOS_RT_STATIC_ROOT_UNSCOPED |
                    (writesComplete ? TALOS_RT_STATIC_ROOT_WRITES_COMPLETE : 0);
      plan.push_back({slot, 0, scope, 0, 0, 0});
    }
    llvm::sort(unscopedActors);
  }
  joinActorRootRows(plan);
  return plan;
}

FailureOr<NativeStaticFanoutPlan> buildNativeStaticFanoutPlan(
    ModuleOp module, const NativeStateLayout &stateLayout,
    const DenseMap<Operation *, uint32_t> &actorSlots,
    const DenseMap<Operation *, SmallVector<Block *>> &bytecodeFragments,
    const DenseSet<Operation *> &runtimeOwnedFanoutActors,
    const DenseSet<Operation *> &runtimeCheckpointActors,
    const DenseSet<Operation *> &rankedActiveActors, bool enabled,
    bool certifiedStaticIsland,
    const NativeActivationInputs &activationInputs) {
  NativeStaticFanoutPlan plan;
  plan.exact = enabled;
  if (!enabled)
    return plan;
  sim::SimDesignOp design;
  sim::forEachDesignOp(module,
                       [&](sim::SimDesignOp candidate) { design = candidate; });
  schedule::ComputeGraphAttr graph =
      design ? design.getComputeGraphAttr() : nullptr;
  if (!graph)
    return module.emitError("static fanout plan requires a compute graph"),
           failure();
  SymbolTable symbols(design);
  DenseMap<uint32_t, SmallVector<uint32_t>> resumeTargets;
  DenseMap<uint32_t, SmallVector<uint32_t>> processSuccessors;
  for (Attribute attribute : graph.getEdges()) {
    auto edge = cast<schedule::ComputeEdgeAttr>(attribute);
    if (edge.getKind() == schedule::ComputeEdgeKind::Resume)
      resumeTargets[edge.getSource()].push_back(edge.getTarget());
    else if (edge.getKind() == schedule::ComputeEdgeKind::ProcessOrder)
      processSuccessors[edge.getSource()].push_back(edge.getTarget());
  }
  // What each wait that the fanout owns watches, by slot and continuation.
  struct OwnedWait {
    SmallVector<schedule::ComputeEffectAttr> watches;
    uint32_t flags;
  };
  std::map<std::pair<uint32_t, uint32_t>, OwnedWait> ownedWatches;
  auto disableExactFanout = [&](StringRef reason, sim::SimFuncOp function,
                                Operation *wait, StringRef id) {
    sim::reportProcessFallback(module, "fanout-disabled", id, function,
                               wait->getLoc(), reason.str());
    if (native::has<native::DebugTiming>(module)) {
      llvm::errs() << "static fanout disabled: " << reason << " in "
                   << function.getSymName() << '\n';
    }
    plan.entries.clear();
    plan.fragments.clear();
    plan.runtimeTransitionStates.clear();
    plan.runtimeWatches.clear();
    plan.clockingEventStates.clear();
    plan.timeStepState.reset();
    plan.exact = false;
  };
  auto resumeClosure = [&](uint32_t suspension) {
    SmallVector<uint32_t> result;
    SmallVector<uint32_t> pending;
    if (auto found = resumeTargets.find(suspension);
        found != resumeTargets.end())
      llvm::append_range(pending, found->second);
    llvm::SmallDenseSet<uint32_t, 16> seen;
    // The resume closure describes one activation body. Do not follow the
    // process-order backedge into the suspension that owns the next event.
    seen.insert(suspension);
    while (!pending.empty()) {
      uint32_t fragment = pending.pop_back_val();
      if (!seen.insert(fragment).second)
        continue;
      result.push_back(fragment);
      if (auto found = processSuccessors.find(fragment);
          found != processSuccessors.end())
        llvm::append_range(pending, found->second);
    }
    llvm::sort(result);
    return result;
  };
  // Keeps the storage or net that the runtime reads through `value` on the
  // transition bridge. False if no fixed range of it is known. No process waits
  // for the change of the clock of a clocking event `tracked` at a location.
  auto bindRuntimeRead = [&](const analysis::HandleFacts &provenance,
                             Value value,
                             std::optional<Location> tracked = {}) {
    auto found = provenance.find(value);
    if (found == provenance.end() || !found->second.descriptor ||
        found->second.dynamic ||
        (found->second.resource != schedule::ComputeResourceKind::Storage &&
         found->second.resource != schedule::ComputeResourceKind::Net))
      return false;
    const auto &fact = found->second;
    uint64_t width = fact.width != 0 ? fact.width : fact.rootWidth;
    if (width == 0 || fact.low > fact.rootWidth ||
        width > fact.rootWidth - fact.low)
      return false;
    const auto &handles =
        fact.resource == schedule::ComputeResourceKind::Storage
            ? stateLayout.storage
            : stateLayout.nets;
    auto handle = handles.find(*fact.descriptor);
    talos_rt_stable_handle_v1 decoded{};
    if (handle == handles.end() ||
        !talos_rt_stable_handle_decode(handle->second, &decoded) ||
        decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC || decoded.offset != 0)
      return false;
    const auto *bound = stateLayout.findBound(decoded.id);
    if (!bound || fact.low > bound->width || width > bound->width - fact.low)
      return false;
    plan.runtimeTransitionStates.insert(decoded.id);
    if (tracked)
      plan.clockingEventStates.insert({decoded.id, *tracked});
    else
      plan.runtimeWatches[decoded.id].push_back(
          {fact.low, width, TALOS_RT_WAIT_EDGE_NONE});
    return true;
  };
  // The runtime owns a fork's automatic handle, whether it is watched
  // alone or with a field (6.21, 9.4.2, 9.4.3). Stores to it need
  // the runtime frame and heap roots, so no static writer can bypass them.
  std::optional<analysis::AutomaticCaptureAnalysis> captures;
  auto watchesAutomaticCell = [&](sim::SimFuncOp function, Block *block,
                                  schedule::ComputeEffectAttr effect) {
    auto wait = dyn_cast<sim::SimSuspendAnyOp>(block->getTerminator());
    auto change = dyn_cast<sim::SimSuspendChangeOp>(block->getTerminator());
    if ((!wait && !change) || function.getEntryKind() != sim::EntryKind::Fork ||
        effect.getResource() != schedule::ComputeResourceKind::Storage ||
        effect.getTarget() != schedule::ComputeTargetKind::Formal ||
        effect.getFormal() >= function.getNumArguments() ||
        !schedule::isChangeTrigger(effect.getTrigger()) ||
        effect.getDeferred() || effect.getDynamic())
      return false;
    Value cell = function.getArgument(effect.getFormal());
    if (!captures)
      captures.emplace(design);
    if (!captures->isAutomatic(cell))
      return false;
    // A block argument can forward the same reference to the retry.
    auto facts = analysis::deriveHandleFacts(function);
    auto sameCell = [&](Value value) {
      return value.getType() == cell.getType() &&
             facts.lookup(value).formal == effect.getFormal();
    };
    auto ref = dyn_cast<sim::RefType>(cell.getType());
    if (!ref || !isa<sim::ClassHandleType>(ref.getElementType()))
      return false;
    return change ? sameCell(change.getWatched())
                  : llvm::any_of(wait.getWatched(), sameCell);
  };
  // Binds the shared variables that the wait at the end of `block` reads while
  // it sleeps. Automatic variables are no part of the plan, and the runtime
  // itself reports an event or a change of an object.
  auto bindConditionReads = [&](sim::SimFuncOp function, Block &block) {
    Operation *wait = block.getTerminator();
    SmallVector<Value> reads;
    auto collect = [&](Value value) {
      if (auto binding = value.getDefiningOp<sim::SimObserverBindOp>())
        llvm::append_range(reads, binding.getDependencies());
      else
        reads.push_back(value);
    };
    if (auto iff = dyn_cast<sim::SimSuspendEdgeIffOp>(wait))
      collect(iff.getCondition());
    else if (auto clocks = dyn_cast<sim::SimSuspendClockSetOp>(wait))
      llvm::for_each(clocks.getConditions(), collect);
    else if (auto observe = dyn_cast<sim::SimSuspendObserveOp>(wait)) {
      llvm::for_each(observe.getPrimaries(), collect);
      llvm::for_each(observe.getConditions(), collect);
    }
    if (reads.empty())
      return true;
    analysis::HandleFacts provenance = analysis::deriveHandleFacts(function);
    return llvm::all_of(reads, [&](Value read) {
      if (isa<sim::EventType, sim::ManagedWatchType>(read.getType()))
        return true;
      auto fact = provenance.find(read);
      const bool automatic =
          fact != provenance.end() &&
          (fact->second.resource == schedule::ComputeResourceKind::Local ||
           (fact->second.formal &&
            function.getArgAttr(
                *fact->second.formal,
                sim::metadata::AutomaticReferenceCapture::getNameStr())));
      return automatic || bindRuntimeRead(provenance, read);
    });
  };
  DenseMap<Operation *, bool> conditionalActors;
  analysis::ComputeGraphBlockIndex graphBlocks;
  const auto monitors = analysis::MonitorWatchAnalysis::compute(design);
  // The runtime admits waits in registration order. It can omit subscriptions
  // unconditionally only when every monitor fits, in any order. A $monitor
  // replaces its predecessor, but each $fmonitor adds a new wait (21.2.3,
  // 21.3.2), so count a file monitor only if its site runs at most once.
  llvm::StringSet<> files;
  bool bounded =
      llvm::all_of(design.getOps<sim::SimFuncOp>(), [&](sim::SimFuncOp fn) {
        if (sim::has<sim::metadata::PersistentMonitor>(fn))
          return monitors.isWatched(fn);
        return !fn.walk([&](sim::SimMonitorRegisterOp op) {
                    if (!op.getDescriptor())
                      return WalkResult::advance();
                    auto spawn =
                        op.getProcess().getDefiningOp<sim::SimSpawnOp>();
                    Block *site = op->getBlock();
                    if (!spawn ||
                        fn.getEntryKind() != sim::EntryKind::Initial ||
                        !files.insert(spawn.getCallee()).second ||
                        llvm::any_of(site->getSuccessors(), [&](Block *next) {
                          return next == site || next->isReachable(site);
                        }))
                      return WalkResult::interrupt();
                    return WalkResult::advance();
                  }).wasInterrupted();
      });
  for (auto [fragmentIndex, node] : llvm::enumerate(graph.getNodes())) {
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(node);
    if (!fragment)
      continue;
    SmallVector<schedule::ComputeEffectAttr> watches;
    for (Attribute effectAttribute : fragment.getEffects()) {
      auto effect = cast<schedule::ComputeEffectAttr>(effectAttribute);
      if (effect.getEffect() == schedule::ComputeEffectKind::Watch)
        watches.push_back(effect);
    }
    sim::SimFuncOp function =
        symbols.lookup<sim::SimFuncOp>(fragment.getFunction().getValue());
    // IEEE 1800-2023 21.2.3: the end of a time slot compares what such a
    // monitor reads, so no write has to reach it.
    if (bounded && monitors.isWatched(function))
      continue;
    Block *block =
        function ? graphBlocks.lookup(function, fragment.getBlock()) : nullptr;
    if (watches.empty()) {
      // An event expression of automatic variables alone has no Watch. The
      // runtime still tests the condition when the event happens, and a
      // computed wait subscribes to all that it reads (IEEE 1800-2023
      // 9.4.2.3), so writes of those variables have to reach it, too.
      if (block && !bindConditionReads(function, *block))
        disableExactFanout("condition of a wait is not statically bound",
                           function, block->getTerminator(), "dynamic-wait");
      continue;
    }
    auto actor =
        function ? actorSlots.find(function.getOperation()) : actorSlots.end();
    if (!function || !block)
      return module.emitError(
                 "static fanout references a stale compute fragment"),
             failure();
    auto bytecode = bytecodeFragments.find(function.getOperation());
    bool bytecodeBlock = bytecode != bytecodeFragments.end() &&
                         llvm::is_contained(bytecode->second, block);
    bool rankedWait = false;
    // Every actor outside the admitted island retains its runtime watch.
    // Exact descriptor roots enter the transition bridge so direct stores
    // still wake those subscriptions in the same time slot. The generated
    // covergroup registration has abstract graph watches and needs its
    // separate operand-based root reconstruction below.
    if (certifiedStaticIsland && (actor == actorSlots.end() || bytecodeBlock ||
                                  runtimeCheckpointActors.contains(function))) {
      // IEEE 1800-2023 21.2.3: a $monitor's change test needs no conditional
      // scheduling of its own: the runtime compares its arguments at the end
      // of each time slot (through the generated loop's postponed hook) or on
      // their transitions, so its exact watched roots only stay on the bridge.
      bool postponedMonitor =
          sim::has<sim::metadata::PersistentMonitor>(function) &&
          ::talos::schedule::has<
              ::talos::schedule::Field::EvalPostponedObservers>(module);
      // A Postponed sampler with fixed inputs needs only the transition
      // bridge (16.5.1). A managed watch discovers its dependencies on
      // each evaluation. Keep conditional scheduling for those samplers
      // so the clock loop need not hand control back on each change.
      bool postponedClockedSampler =
          function->hasAttr("internal") &&
          function.getEntryKind() == sim::EntryKind::Always &&
          llvm::any_of(function.getBody(), [](Block &bodyBlock) {
            return llvm::any_of(bodyBlock, [](Operation &op) {
              return isa<sim::SimClockedSampleUpdateOp>(op);
            });
          });
      // The veto covers the actor, but each conditional wait has its
      // own source position. Report each site once across all fragments.
      auto inserted = conditionalActors.try_emplace(function, false);
      if (inserted.second && !runtimeOwnedFanoutActors.contains(function))
        function.walk([&](Operation *operation) {
          if (auto observe = dyn_cast<sim::SimSuspendObserveOp>(operation)) {
            if (postponedMonitor)
              return;
            if (postponedClockedSampler &&
                observe.getResumeRegion() == sim::EventRegion::Postponed) {
              auto watchesDynamicValue = [](Value condition) {
                auto bind = condition.getDefiningOp<sim::SimObserverBindOp>();
                return bind &&
                       llvm::any_of(bind.getDependencies(), [](Value read) {
                         return isa<sim::ManagedWatchType>(read.getType());
                       });
              };
              if (!llvm::any_of(observe.getPrimaries(), watchesDynamicValue) &&
                  !llvm::any_of(observe.getConditions(), watchesDynamicValue))
                return;
            }
          }
          // A repeat event control has no condition and resumes in the
          // caller's region (SimSuspendClockSetOp::verify). The runtime
          // counts occurrences of the primary watches bound below (9.4.5).
          if (auto clocks = dyn_cast<sim::SimSuspendClockSetOp>(operation);
              clocks && clocks.getRepeatEvent())
            return;
          if (isa<sim::SimSuspendClockSetOp, sim::SimSuspendObserveOp,
                  sim::SimCovergroupClockEventRegisterOp,
                  sim::SimEventSnapshotRegisterOp>(operation)) {
            inserted.first->second = true;
            disableExactFanout("runtime watch needs conditional scheduling",
                               function, operation, "conditional-wait");
          }
        });
      if (inserted.first->second)
        continue;
      if (runtimeOwnedFanoutActors.contains(function.getOperation()) &&
          ::talos::schedule::has<
              ::talos::schedule::Field::CovergroupClockingSampler>(function)) {
        // Computed covergroup primaries expose an abstract graph Watch: the
        // runtime indexes their exact static dependencies from the serialized
        // observer plan. Reconstruct those same roots from the bound observer
        // operands so direct AOT publications retain the transition bridge
        // without pretending that the cold actor owns a generated slot.
        analysis::HandleFacts provenance =
            analysis::deriveHandleFacts(function);
        auto registrations =
            function.getOps<sim::SimCovergroupClockEventRegisterOp>();
        auto registration =
            llvm::find_if(registrations, [](auto) { return true; });
        if (registration == registrations.end()) {
          disableExactFanout("covergroup clock actor has no registration",
                             function, block->getTerminator(),
                             "covergroup-clock");
          continue;
        }
        sim::SimCovergroupClockEventRegisterOp registrationOp = *registration;
        // Only primary expressions subscribe to publications. An `iff`
        // expression is evaluated when one of those primaries fires and reads
        // its other inputs from canonical state; it must not make those inputs
        // independent transition roots.
        SmallVector<Value> observers(registrationOp.getPrimaries());
        bool valid = true;
        for (Value observer : observers) {
          auto binding = observer.getDefiningOp<sim::SimObserverBindOp>();
          if (!binding) {
            valid = false;
            break;
          }
          for (Value dependency : binding.getDependencies()) {
            if (isa<sim::EventType, sim::ManagedWatchType>(
                    dependency.getType()))
              continue;
            if (!bindRuntimeRead(provenance, dependency)) {
              valid = false;
              break;
            }
          }
          if (!valid)
            break;
        }
        if (!valid)
          disableExactFanout(
              "covergroup clock observer dependency is not statically bound",
              function, block->getTerminator(), "covergroup-clock");
        continue;
      }
      // IEEE 1800-2023 9.4.2.3: the runtime tests the condition of a wait
      // when the event happens, so a write of the condition has to reach it
      // before a later event does. The graph has the condition as a Read, and
      // the wait can belong to a process that the runtime owns.
      if (!bindConditionReads(function, *block)) {
        disableExactFanout("condition of a wait is not statically bound",
                           function, block->getTerminator(), "dynamic-wait");
        continue;
      }
      // Every runtime-owned input still requires publication, including
      // inputs of actors with no slot in the generated plan.
      for (schedule::ComputeEffectAttr effect : watches) {
        if (analysis::isRuntimeWakeup(effect) ||
            watchesAutomaticCell(function, block, effect))
          continue;
        if (!analysis::isExactWatch(effect)) {
          disableExactFanout("runtime watch is not statically bound", function,
                             block->getTerminator(), "dynamic-wait");
          continue;
        }
        const auto &handles =
            effect.getResource() == schedule::ComputeResourceKind::Storage
                ? stateLayout.storage
                : stateLayout.nets;
        auto handle = handles.find(effect.getDescriptor());
        if (handle == handles.end())
          return block->getTerminator()->emitError(
                     "runtime fanout references unknown state"),
                 failure();
        talos_rt_stable_handle_v1 decoded{};
        if (!talos_rt_stable_handle_decode(handle->second, &decoded) ||
            decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC ||
            decoded.offset != 0)
          return block->getTerminator()->emitError(
                     "runtime fanout has an invalid native root"),
                 failure();
        const auto *bound = stateLayout.findBound(decoded.id);
        if (!bound || effect.getLow() > bound->width ||
            effect.getWidth() > bound->width - effect.getLow())
          return block->getTerminator()->emitError(
                     "runtime fanout range is out of bounds"),
                 failure();
        // Keep the watched root on the transition bridge so static and
        // periodic writers publish at the original point in the slot.
        plan.runtimeTransitionStates.insert(decoded.id);
        using Trigger = schedule::ComputeTriggerKind;
        const uint32_t event =
            effect.getTrigger() == Trigger::Posedge ? TALOS_RT_WAIT_EDGE_POSEDGE
            : effect.getTrigger() == Trigger::Negedge
                ? TALOS_RT_WAIT_EDGE_NEGEDGE
            : effect.getTrigger() == Trigger::ChangeToBits
                ? TALOS_RT_WAIT_CHANGE_TO_BITS
            : effect.getTrigger() == Trigger::Both ? TALOS_RT_WAIT_EDGE_BOTH
                                                   : TALOS_RT_WAIT_EDGE_CHANGE;
        const bool edge = !talos_rt_is_change_wait(event);
        plan.runtimeWatches[decoded.id].push_back(
            {effect.getLow(), edge ? 1 : effect.getWidth(), event});
      }
      // A source-ordered Active handoff keeps its canonical frame and rank.
      // The Watch ranges cover every operand of a fixed change wait. The
      // static publication table can wake that same frame while it actually
      // waits here (1800-2023 4.6(a), 4.7, 9.4.2).
      Operation *wait = block->getTerminator();
      auto any = dyn_cast<sim::SimSuspendAnyOp>(wait);
      rankedWait =
          actor != actorSlots.end() && !bytecodeBlock &&
          !::talos::schedule::has<schedule::metadata::ownUpdatesIgnoredWait>(
              wait) &&
          rankedActiveActors.contains(function) &&
          function.getHomeRegion() == sim::EventRegion::Active &&
          (isa<sim::SimSuspendChangeOp>(wait) ||
           (any && llvm::all_of(any.getEdges(), sim::isChangeWait))) &&
          llvm::all_of(watches, [](schedule::ComputeEffectAttr watch) {
            return schedule::isChangeTrigger(watch.getTrigger()) &&
                   watch.getResource() != schedule::ComputeResourceKind::Object;
          });
      if (!rankedWait)
        continue;
    }
    if (actor == actorSlots.end()) {
      disableExactFanout("watched actor has no static slot", function,
                         block->getTerminator(), "runtime-process-wait");
      continue;
    }
    Operation *terminator = block->getTerminator();
    if (::talos::schedule::has<schedule::metadata::ownUpdatesIgnoredWait>(
            terminator)) {
      disableExactFanout("wait ignores its own deferred updates", function,
                         terminator, "unsupported-wait");
      continue;
    }
    schedule::ContinuationSiteAttr site;
    if (auto suspend = dyn_cast<sim::SimSuspendChangeOp>(terminator))
      site = suspend.getSiteAttr();
    else if (auto suspend = dyn_cast<sim::SimSuspendEdgeOp>(terminator))
      site = suspend.getSiteAttr();
    else if (auto suspend = dyn_cast<sim::SimSuspendAnyOp>(terminator))
      site = suspend.getSiteAttr();
    else if (auto suspend = dyn_cast<sim::SimSuspendClockSetOp>(terminator)) {
      // IEEE 1800-2017 31.7 samples `&&&` only after a primary timing event.
      // The compute graph therefore exposes only primary Watch effects here;
      // a compiled condition read must not become a fanout dependency.
      site = suspend.getSiteAttr();
    } else {
      disableExactFanout("watch is not owned by a fixed suspension", function,
                         block->getTerminator(), "unsupported-wait");
      continue;
    }
    if (!site || site.getId() == 0)
      return terminator->emitError(
                 "static fanout suspension has no continuation metadata"),
             failure();
    const bool suppressActiveSelf =
        ::talos::schedule::has<schedule::metadata::proceduralEventWait>(
            terminator) ||
        ::talos::schedule::has<schedule::metadata::topLevelWildcardWait>(
            terminator);
    const uint32_t flags =
        (suppressActiveSelf ? TALOS_RT_FANOUT_SUPPRESS_ACTIVE_SELF : 0) |
        (::talos::schedule::has<schedule::metadata::takesClientChanges>(
             terminator)
             ? TALOS_RT_FANOUT_TAKE_CLIENT_CHANGES
             : 0) |
        (rankedWait ? TALOS_RT_FANOUT_RANKED_WAIT : 0);
    // Waits that resume in one block share its continuation, by which alone a
    // row finds the process asleep: the rows of one arm of a branch would also
    // end the wait of the other. The rows of equal waits are the same.
    auto [owned, first] = ownedWatches.try_emplace(
        {actor->second, site.getId()}, OwnedWait{watches, flags});
    if (!first && (owned->second.flags != flags ||
                   owned->second.watches.size() != watches.size() ||
                   !llvm::all_of(watches, [&](schedule::ComputeEffectAttr w) {
                     return llvm::is_contained(owned->second.watches, w);
                   }))) {
      disableExactFanout("waits that differ resume at one place", function,
                         terminator, "unsupported-wait");
      continue;
    }
    auto &fragments = plan.fragments[{actor->second, site.getId()}];
    uint32_t graphIndex = static_cast<uint32_t>(fragmentIndex);
    // Keep the suspension itself as the stable physical ownership anchor.
    // Fusion may consume the Resume edge while retaining the source fragment
    // in the direct body's FragmentABI, in which case the post-resume closure
    // is empty but ownership is still exact and unambiguous.
    fragments.push_back(graphIndex);
    SmallVector<uint32_t> activation = resumeClosure(graphIndex);
    llvm::append_range(fragments, activation);
    llvm::sort(fragments);
    fragments.erase(std::unique(fragments.begin(), fragments.end()),
                    fragments.end());
    if (!first)
      continue;
    // IEEE 1800-2023 4.3, 9.2.2.2.1, 10.3.2: the complete, exclusive outputs of
    // a repeatable activation already hold the values its live input lanes
    // compute, so running it after a change outside those lanes is not
    // observable. Generated wakes cover only the live lanes. The source wait
    // keeps its sensitivity for the generic scheduler after deoptimization.
    const analysis::ActivationMemoryAnalysis::Ranges *liveLanes = nullptr;
    if (!rankedWait && activationInputs.sourceGraph == graph &&
        activationInputs.repeatable.contains(function.getSymNameAttr()))
      if (auto found = activationInputs.liveIns.find(function.getSymNameAttr());
          found != activationInputs.liveIns.end())
        liveLanes = &found->second;
    auto laneOverlap = [](const analysis::Range &lane,
                          schedule::ComputeEffectAttr effect) {
      return lane.low < effect.getLow() + effect.getWidth() &&
             effect.getLow() < lane.low + lane.width;
    };
    // An activation with no live watched lane keeps its source wait: it needs
    // an owner even though no generated wake could change its outputs.
    if (liveLanes && llvm::none_of(watches, [&](auto effect) {
          auto root = analysis::ActivationMemoryAnalysis::getRoot(
              effect.getResource(), effect.getDescriptor());
          return root && llvm::any_of(*liveLanes, [&](const auto &lane) {
                   return lane.root == *root && laneOverlap(lane, effect);
                 });
        }))
      liveLanes = nullptr;
    bool hasDynamicWatch =
        llvm::any_of(watches, [](schedule::ComputeEffectAttr effect) {
          return effect.getDynamic();
        });
    if (hasDynamicWatch)
      liveLanes = nullptr;
    std::map<std::pair<uint32_t, uint64_t>, uint64_t> narrowed;
    uint32_t narrowedFlags = 0;
    for (schedule::ComputeEffectAttr effect : watches) {
      if (effect.getTarget() != schedule::ComputeTargetKind::Descriptor ||
          effect.getDeferred() ||
          (effect.getResource() != schedule::ComputeResourceKind::Storage &&
           effect.getResource() != schedule::ComputeResourceKind::Net)) {
        disableExactFanout("watch has dynamic descriptor provenance", function,
                           block->getTerminator(), "dynamic-wait");
        continue;
      }
      const bool dynamicWatch = effect.getDynamic();
      const auto &handles =
          effect.getResource() == schedule::ComputeResourceKind::Storage
              ? stateLayout.storage
              : stateLayout.nets;
      auto handle = handles.find(effect.getDescriptor());
      if (handle == handles.end())
        return terminator->emitError(
                   "static fanout references an unknown state descriptor"),
               failure();
      talos_rt_stable_handle_v1 decoded{};
      if (!talos_rt_stable_handle_decode(handle->second, &decoded) ||
          decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC || decoded.offset != 0)
        return terminator->emitError(
                   "static fanout descriptor has an invalid native root"),
               failure();
      const auto *bound = stateLayout.findBound(decoded.id);
      if (!bound || effect.getWidth() == 0 || effect.getLow() > bound->width ||
          effect.getWidth() > bound->width - effect.getLow())
        return terminator->emitError("static fanout range is out of bounds"),
               failure();
      // IEEE 1800-2023 4.5, 9.4.2: preserve the static actor/continuation
      // entry, but publish through the runtime for Reactive consumers and for
      // waits with dynamic watch selection (25.9) so runtime publication can
      // check the armed wait record.
      if (function.getHomeRegion() == sim::EventRegion::Reactive ||
          hasDynamicWatch)
        plan.runtimeTransitionStates.insert(decoded.id);
      uint32_t edge;
      switch (effect.getTrigger()) {
      case schedule::ComputeTriggerKind::Change:
        edge = TALOS_RT_WAIT_EDGE_CHANGE;
        break;
      case schedule::ComputeTriggerKind::ChangeToBits:
        edge = TALOS_RT_WAIT_CHANGE_TO_BITS;
        break;
      case schedule::ComputeTriggerKind::Posedge:
        edge = TALOS_RT_WAIT_EDGE_POSEDGE;
        break;
      case schedule::ComputeTriggerKind::Negedge:
        edge = TALOS_RT_WAIT_EDGE_NEGEDGE;
        break;
      case schedule::ComputeTriggerKind::Both:
        edge = TALOS_RT_WAIT_EDGE_BOTH;
        break;
      default:
        disableExactFanout("watch has unsupported trigger", function,
                           block->getTerminator(), "unsupported-wait");
        continue;
      }
      // IEEE 1800-2023 9.4.2 defines a vector edge event in terms of the
      // expression's least significant bit. Keep the full watched range for
      // change sensitivity and for dynamic watches (whose LSB offset is
      // chosen at runtime inside the candidate range), and encode statically
      // addressed edge fanout as its single LSB.
      uint64_t fanoutWidth = (talos_rt_is_change_wait(edge) || dynamicWatch)
                                 ? effect.getWidth()
                                 : 1;
      if (liveLanes && edge == TALOS_RT_WAIT_EDGE_CHANGE) {
        auto root = analysis::ActivationMemoryAnalysis::getRoot(
            effect.getResource(), effect.getDescriptor());
        // One wake per source watch: the hull of its live lanes. An indexed
        // store tests every wake on its root, so a wake per lane multiplies
        // publication code; a hull bit only re-runs the activation
        // unobservably.
        uint64_t low = UINT64_MAX, high = 0;
        for (const auto &lane : *liveLanes)
          if (root && lane.root == *root && laneOverlap(lane, effect)) {
            low = std::min(low, std::max(lane.low, effect.getLow()));
            high =
                std::max(high, std::min(lane.low + lane.width,
                                        effect.getLow() + effect.getWidth()));
          }
        if (low < high) {
          auto [slot, inserted] = narrowed.try_emplace({decoded.id, low}, high);
          if (!inserted)
            slot->second = std::max(slot->second, high);
        }
        narrowedFlags = flags;
        // The check of the waits compares what a process watches.
        if (native::has<native::CheckWakeups>(module))
          narrowedFlags |= TALOS_RT_FANOUT_LIVE_INPUTS;
        continue;
      }
      const uint32_t rowFlags =
          flags | (dynamicWatch ? TALOS_RT_FANOUT_DYNAMIC_WATCH : 0);
      plan.entries.push_back({decoded.id, actor->second, site.getId(), edge,
                              UINT32_MAX, rowFlags, effect.getLow(),
                              fanoutWidth, 0, 0});
    }
    // One wake per maximal live range: watches can overlap and lanes can abut.
    for (auto current = narrowed.begin(); current != narrowed.end();) {
      auto [state, low] = current->first;
      uint64_t high = current->second;
      auto next = std::next(current);
      while (next != narrowed.end() && next->first.first == state &&
             next->first.second <= high) {
        high = std::max(high, next->second);
        ++next;
      }
      plan.entries.push_back({state, actor->second, site.getId(),
                              TALOS_RT_WAIT_EDGE_CHANGE, UINT32_MAX,
                              narrowedFlags, low, high - low, 0, 0});
      current = next;
    }
  }
  // The runtime records each clocking event that `##0`, a drive or a wait for
  // the block asks for later in the time step (IEEE 1800-2023 14.10, 14.11,
  // 14.16). No process waits for the event then, so the graph has no watch, and
  // generated code has to publish each change of the clock.
  design.walk([&](sim::SimFuncOp function) {
    std::optional<analysis::HandleFacts> provenance;
    function.walk([&](sim::SimTimeStepNotifyOp notify) {
      // The runtime enters a step that a process asked for.
      if (!plan.exact || notify.getOnce())
        return;
      if (!provenance)
        provenance = analysis::deriveHandleFacts(function);
      auto fact = provenance->find(notify.getStep());
      talos_rt_stable_handle_v1 decoded{};
      if (fact != provenance->end() && fact->second.descriptor &&
          !fact->second.dynamic && fact->second.low == 0 &&
          fact->second.resource == schedule::ComputeResourceKind::Storage)
        if (auto handle = stateLayout.storage.find(*fact->second.descriptor);
            handle != stateLayout.storage.end() &&
            talos_rt_stable_handle_decode(handle->second, &decoded) &&
            decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC &&
            decoded.offset == 0 && stateLayout.findBound(decoded.id)) {
          plan.timeStepState = decoded.id;
          return;
        }
      disableExactFanout("time step bit is not statically bound", function,
                         notify, "dynamic-wait");
    });
    function.walk([&](sim::SimClockingOutputTrackOp track) {
      if (!plan.exact)
        return;
      if (!provenance)
        provenance = analysis::deriveHandleFacts(function);
      if (!bindRuntimeRead(*provenance, track.getClock(), track.getLoc()))
        disableExactFanout("clocking event is not statically bound", function,
                           track, "dynamic-wait");
    });
  });
  llvm::sort(plan.entries, [](const auto &lhs, const auto &rhs) {
    return std::tuple{lhs.static_state, lhs.low_bit,    lhs.bit_width,
                      lhs.edge,         lhs.actor_slot, lhs.continuation} <
           std::tuple{rhs.static_state, rhs.low_bit,    rhs.bit_width,
                      rhs.edge,         rhs.actor_slot, rhs.continuation};
  });
  auto sameWake = [](const auto &lhs, const auto &rhs) {
    return lhs.static_state == rhs.static_state &&
           lhs.actor_slot == rhs.actor_slot &&
           lhs.continuation == rhs.continuation && lhs.edge == rhs.edge &&
           lhs.low_bit == rhs.low_bit && lhs.bit_width == rhs.bit_width;
  };
  // Edge watches of different widths with the same low bit, such as
  // `posedge v or posedge v[0]`, are one event (IEEE 1800-2023 9.4.2).
  // Likewise, a static watch on the same root and range subsumes a dynamic
  // candidate watch for the same continuation.
  SmallVector<talos_rt_static_fanout_entry> mergedEntries;
  mergedEntries.reserve(plan.entries.size());
  for (const talos_rt_static_fanout_entry &entry : plan.entries) {
    if (!mergedEntries.empty() && sameWake(mergedEntries.back(), entry)) {
      talos_rt_static_fanout_entry &prev = mergedEntries.back();
      const uint32_t nonDynamicMask = ~TALOS_RT_FANOUT_DYNAMIC_WATCH;
      if ((prev.reserved & nonDynamicMask) ==
              (entry.reserved & nonDynamicMask) &&
          (!talos_rt_is_change_wait(entry.edge) ||
           ((prev.reserved | entry.reserved) &
            TALOS_RT_FANOUT_DYNAMIC_WATCH))) {
        if (!((prev.reserved & TALOS_RT_FANOUT_DYNAMIC_WATCH) &&
              (entry.reserved & TALOS_RT_FANOUT_DYNAMIC_WATCH)))
          prev.reserved &= nonDynamicMask;
        continue;
      }
    }
    mergedEntries.push_back(entry);
  }
  plan.entries.assign(mergedEntries.begin(), mergedEntries.end());
  if (std::adjacent_find(plan.entries.begin(), plan.entries.end(), sameWake) !=
      plan.entries.end())
    return module.emitError("static fanout entry is duplicated"), failure();
  return plan;
}

FailureOr<NativeThreeTierPlan>
buildNativeThreeTierPlan(ModuleOp module,
                         const NativeStateLayout &stateLayout) {
  NativeThreeTierPlan result;
  sim::SimDesignOp design;
  sim::forEachDesignOp(module,
                       [&](sim::SimDesignOp candidate) { design = candidate; });
  if (!design)
    return result;
  auto schedule =
      ::talos::schedule::get<schedule::metadata::threeTierSchedule>(design);
  if (!schedule)
    return result;
  if (schedule.getSourceGraph() != design.getComputeGraphAttr())
    return design.emitOpError("has stale three-tier schedule metadata"),
           failure();
  result.ownerCount = schedule.getOwnerCount();
  result.sourceGraph = schedule.getSourceGraph();

  auto resolveRange = [&](schedule::InductiveRootAttr root)
      -> FailureOr<std::optional<NativePromotionRange>> {
    const auto &handles =
        root.getResource() == schedule::ComputeResourceKind::Storage
            ? stateLayout.storage
            : stateLayout.nets;
    auto handle = handles.find(root.getDescriptor());
    if (handle == handles.end())
      return design.emitOpError(
                 "promotion closure references an unknown native root"),
             failure();
    talos_rt_stable_handle_v1 decoded{};
    if (!talos_rt_stable_handle_decode(handle->second, &decoded) ||
        decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC || decoded.offset != 0)
      return design.emitOpError(
                 "promotion closure has a non-static native root"),
             failure();
    const auto *bound = stateLayout.findBound(decoded.id);
    if (!bound)
      return design.emitOpError(
                 "promotion closure is absent from native state layout"),
             failure();
    // A physically two-state root has no mutable unknown bits and therefore
    // contributes nothing to the cold promotion scan.
    if (!bound->fourState)
      return std::optional<NativePromotionRange>{};
    return std::optional<NativePromotionRange>{
        NativePromotionRange{bound->offset, bound->width}};
  };

  for (Attribute attribute : schedule.getKernels()) {
    auto kernel = cast<schedule::ScheduledKernelAttr>(attribute);
    NativeThreeTierKernelPlan planned;
    planned.id = kernel.getId();
    planned.owner = kernel.getOwner();
    planned.readyBit = kernel.getReadyBit();
    planned.tier = kernel.getTier();
    planned.schedule = kernel.getSchedule();
    planned.loweringReady = kernel.getLoweringReady();
    planned.memberCount = static_cast<uint32_t>(kernel.getFragments().size());
    for (int64_t member : kernel.getFragments().asArrayRef()) {
      if (member < 0 || static_cast<uint64_t>(member) > UINT32_MAX)
        return design.emitOpError(
                   "three-tier kernel has an invalid fragment ID"),
               failure();
      planned.memberIDs.push_back(static_cast<uint32_t>(member));
    }
    planned.twoStateEligible = kernel.getTwoStateEligible();
    if (planned.twoStateEligible)
      for (Attribute rootAttribute : kernel.getPromotionRoots()) {
        FailureOr<std::optional<NativePromotionRange>> range =
            resolveRange(cast<schedule::InductiveRootAttr>(rootAttribute));
        if (failed(range))
          return failure();
        if (*range)
          planned.promotionRanges.push_back(**range);
      }
    llvm::sort(planned.promotionRanges, [](const auto &lhs, const auto &rhs) {
      return std::tie(lhs.bitOffset, lhs.bitWidth) <
             std::tie(rhs.bitOffset, rhs.bitWidth);
    });
    planned.promotionRanges.erase(
        std::unique(planned.promotionRanges.begin(),
                    planned.promotionRanges.end(),
                    [](const auto &lhs, const auto &rhs) {
                      return lhs.bitOffset == rhs.bitOffset &&
                             lhs.bitWidth == rhs.bitWidth;
                    }),
        planned.promotionRanges.end());
    result.kernels.push_back(std::move(planned));
  }
  for (Attribute attribute : schedule.getIngress()) {
    auto ingress = cast<schedule::SchedulerIngressAttr>(attribute);
    result.ingress.push_back(
        {ingress.getFragment(), ingress.getOwner(), ingress.getReadyBit()});
  }
  return result;
}

bool isNativePeriodicAliasEntry(ArrayRef<NativePeriodicAlias> periodicAliases,
                                const talos_rt_static_fanout_entry &entry) {
  return llvm::any_of(periodicAliases, [&](const NativePeriodicAlias &alias) {
    // The planner proves this continuation has exactly one change wait on
    // its copied input. SourceStaticState is now the transitive calendar root;
    // the actor/site identity still names the original forwarding activation.
    return alias.getForwardingActorSlot() == entry.actor_slot &&
           alias.getForwardingContinuation() == entry.continuation;
  });
}

FailureOr<NativeEvalOwnershipPlan>
buildNativeEvalOwnershipPlan(ModuleOp module,
                             const NativeStateLayout &stateLayout,
                             const NativeStaticFanoutPlan &fanoutPlan,
                             ArrayRef<NativeDirectFragment> directFragments,
                             ArrayRef<NativePeriodicAlias> periodicAliases) {
  NativeEvalOwnershipPlan result;
  result.fanoutOwners.reserve(fanoutPlan.entries.size());
  result.periodicFanoutOwners.reserve(fanoutPlan.entries.size());

  auto fragmentsFor = [&](const talos_rt_static_fanout_entry &entry) {
    auto fragments =
        fanoutPlan.fragments.find({entry.actor_slot, entry.continuation});
    return fragments == fanoutPlan.fragments.end()
               ? ArrayRef<uint32_t>{}
               : ArrayRef<uint32_t>(fragments->second);
  };
  // A fused instance coordinator replaces each physical source activation in
  // its certified fragment set. Other direct bodies from those source actors
  // can remain as callable helpers, but must not independently own fanout.
  // Index coordinator coverage once so the common ownership path is linear.
  DenseMap<uint32_t, unsigned> coordinatorOwners;
  for (auto [index, candidate] : llvm::enumerate(directFragments)) {
    if (!candidate.instanceCoordinator)
      continue;
    for (uint32_t fragment : candidate.fragmentIDs) {
      auto [entry, inserted] =
          coordinatorOwners.try_emplace(fragment, static_cast<unsigned>(index));
      if (!inserted && entry->second != index)
        return module.emitError(
                   "eval fragment belongs to multiple instance coordinators"),
               failure();
    }
  }

  // Index the remaining graph certificates by fragment. Each physical owner
  // is resolved once below by counting only candidates mentioned by its
  // fragments; this avoids the previous fanout x body x fragment scan.
  DenseMap<uint32_t, SmallVector<unsigned>> fragmentCandidates;
  for (auto [index, candidate] : llvm::enumerate(directFragments))
    for (uint32_t fragment : candidate.fragmentIDs)
      fragmentCandidates[fragment].push_back(index);
  DenseMap<std::pair<uint32_t, uint32_t>, NativeEvalFanoutOwner> fallbackOwners;

  // Preserve physical actor/site identity when fusion did not absorb the
  // activation. This avoids comparing every ordinary fanout entry with every
  // generated body.
  DenseMap<std::pair<uint32_t, uint32_t>, unsigned> exactOwners;
  for (auto [index, candidate] : llvm::enumerate(directFragments)) {
    auto key = std::pair{candidate.actorSlot, candidate.continuation};
    auto [entry, inserted] =
        exactOwners.try_emplace(key, static_cast<unsigned>(index));
    if (!inserted && entry->second != index)
      return module.emitError(
                 "physical scheduler owner maps to multiple generated bodies"),
             failure();
  }

  DenseSet<std::pair<uint32_t, uint32_t>> projectedContinuations;
  for (const auto &alias : periodicAliases)
    projectedContinuations.insert(
        {alias.getForwardingActorSlot(), alias.getForwardingContinuation()});
  DenseSet<std::pair<uint32_t, uint32_t>> dynamicContinuations;
  for (const talos_rt_static_fanout_entry &entry : fanoutPlan.entries)
    if (entry.reserved & TALOS_RT_FANOUT_DYNAMIC_WATCH)
      dynamicContinuations.insert({entry.actor_slot, entry.continuation});
  for (const talos_rt_static_fanout_entry &entry : fanoutPlan.entries) {
    if ((entry.reserved &
         (TALOS_RT_FANOUT_RANKED_WAIT | TALOS_RT_FANOUT_DYNAMIC_WATCH)) ||
        dynamicContinuations.contains({entry.actor_slot, entry.continuation})) {
      result.fanoutOwners.emplace_back();
      result.periodicFanoutOwners.emplace_back();
      continue;
    }
    bool projectedCopy =
        projectedContinuations.contains({entry.actor_slot, entry.continuation});
    if (projectedCopy) {
      NativeEvalFanoutOwner owner{NativeEvalFanoutOwnerKind::PeriodicAlias,
                                  UINT32_MAX};
      result.fanoutOwners.push_back(owner);
      result.periodicFanoutOwners.push_back(owner);
      continue;
    }

    ArrayRef<uint32_t> plannedFragments = fragmentsFor(entry);
    if (plannedFragments.empty()) {
      result.fanoutOwners.emplace_back();
      result.periodicFanoutOwners.emplace_back();
      continue;
    }
    std::optional<unsigned> coordinator;
    bool coordinatorCovers = true;
    for (uint32_t fragment : plannedFragments) {
      auto owner = coordinatorOwners.find(fragment);
      if (owner == coordinatorOwners.end()) {
        coordinatorCovers = false;
        break;
      }
      if (coordinator && *coordinator != owner->second)
        return module.emitError(
                   "typed scheduler owner crosses instance coordinators"),
               failure();
      coordinator = owner->second;
    }
    std::optional<unsigned> exact;
    if (auto foundExact =
            exactOwners.find({entry.actor_slot, entry.continuation});
        foundExact != exactOwners.end())
      exact = foundExact->second;
    auto physicalOwner = std::pair{entry.actor_slot, entry.continuation};
    NativeEvalFanoutOwner genericOwner;
    if (exact) {
      genericOwner = {NativeEvalFanoutOwnerKind::Direct,
                      static_cast<uint32_t>(*exact)};
    } else if (coordinatorCovers && coordinator) {
      genericOwner = {NativeEvalFanoutOwnerKind::Direct,
                      static_cast<uint32_t>(*coordinator)};
    } else if (auto cached = fallbackOwners.find(physicalOwner);
               cached != fallbackOwners.end()) {
      genericOwner = cached->second;
    } else {
      DenseMap<unsigned, unsigned> coverage;
      for (uint32_t fragment : plannedFragments)
        for (unsigned candidate : fragmentCandidates.lookup(fragment))
          ++coverage[candidate];
      std::optional<unsigned> direct;
      for (auto [candidate, count] : coverage) {
        if (count != plannedFragments.size())
          continue;
        if (direct && *direct != candidate)
          return module.emitError(
                     "typed scheduler owner maps to multiple generated bodies"),
                 failure();
        direct = candidate;
      }
      // Complete coverage in the current graph generation is the only
      // fallback after exact physical identity and a certified coordinator.
      genericOwner =
          direct ? NativeEvalFanoutOwner{NativeEvalFanoutOwnerKind::Direct,
                                         static_cast<uint32_t>(*direct)}
                 : NativeEvalFanoutOwner{};
      fallbackOwners.try_emplace(physicalOwner, genericOwner);
    }
    result.fanoutOwners.push_back(genericOwner);
    result.periodicFanoutOwners.push_back(
        coordinatorCovers && coordinator
            ? NativeEvalFanoutOwner{NativeEvalFanoutOwnerKind::Direct,
                                    static_cast<uint32_t>(*coordinator)}
            : genericOwner);
  }
  return result;
}

} // namespace talos::detail
