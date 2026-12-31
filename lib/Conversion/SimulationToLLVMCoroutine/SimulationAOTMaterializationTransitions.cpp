//===- SimulationAOTMaterializationTransitions.cpp - Kernel transitions ---===//
//
// Rewriting the private eval bodies of clock kernels: runtime transition calls
// become direct ingress publications, and NBA staging becomes ordered records,
// whole-root banks and dynamic slots. Also defines the shared helper
// wholeNBAField.
//
//===----------------------------------------------------------------------===//

#include "NativeEvalPlanBuilder.h"

#include "NativeHandleChain.h"
#include "NativeRuntimeCalls.h"
#include "SimulationAOTPlanning.h"
#include "SimulationEvalNBAQueue.h"
#include "SimulationEvalReadySet.h"
#include "SimulationProcessWrapperLowering.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Conversion/SimulationToLLVMCoroutine.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"

#include "talos/Conversion/RuntimeToLLVM.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHandle.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringMap.h"

using namespace mlir;

namespace talos::detail {

/// Whether the guard of the two-state body `function` proves that `width` state
/// bits at `offset` are known: it tests the promotion ranges and nothing else
/// (analysis::GuardedCover).
static bool isKnownOnEntry(sim::SimFuncOp function, uint64_t offset,
                           uint64_t width) {
  if (!function ||
      !schedule::has<schedule::Field::EvalSelectedTwoState>(function))
    return false;
  auto ranges =
      schedule::get<schedule::Field::EvalLocalPromotionRanges>(function);
  if (!ranges)
    return false;
  // Pairs of offset and width, sorted by offset.
  uint64_t known = offset, end = offset + width;
  ArrayRef<int64_t> encoded = ranges.asArrayRef();
  for (size_t index = 0; index + 1 < encoded.size() && known < end;
       index += 2) {
    uint64_t low = encoded[index], high = low + encoded[index + 1];
    if (low > known)
      break;
    known = std::max(known, high);
  }
  return known >= end;
}

// Generated and runtime captures share a summary and leaf bit for each NBA
// root. The coordinator consults these at the Active/Inactive to NBA cut.
static void markPendingNBARoot(OpBuilder &builder, Location loc,
                               uint32_t root) {
  Type i64 = builder.getI64Type();
  auto mark = [&](schedule::NBAIndex index, uint32_t bit) {
    Value prior = loadNBAIndex(builder, loc, index, bit / 64, root,
                               /*canonicalCapture=*/true);
    Value mask = llvmConstant(builder, loc, i64, uint64_t{1} << (bit % 64));
    storeNBAIndex(builder, loc, arith::OrIOp::create(builder, loc, prior, mask),
                  index, bit / 64, root, /*canonicalCapture=*/true);
  };
  mark(schedule::NBAIndex::DirtyRoots, root);
  mark(schedule::NBAIndex::DirtySummary, root / 64);
}

Value wholeNBAField(OpBuilder &builder, Location loc, StringRef bank,
                    StringRef field) {
  return LLVM::AddressOfOp::create(
      builder, loc, LLVM::LLVMPointerType::get(builder.getContext()),
      (Twine(bank) + "." + field).str());
}

// Preserve the current image until NBA. On the first write a stable source
// can supply its exact comparison against CURRENT. After a second write the
// stored mask instead describes transitions *between captures*, so both a
// cold interposed writer and the barrier may compare against their own image.
// A two-state bank captures no X/Z bits: a two-state executable simulates
// every variable as a 2-state type, which holds no X or Z (IEEE 1800-2023
// 6.11.2).
static void emitWholeNBACapture(OpBuilder &builder, Operation *nbaStage,
                                StringRef bank, uint32_t root, unsigned width,
                                Value enabled, Value source,
                                Value sourceUnknown,
                                ArrayRef<Value> initialChanges, bool twoState) {
  Location loc = nbaStage->getLoc();
  Type scalar = IntegerType::get(builder.getContext(), width);
  Type i32 = builder.getI32Type();
  Block *before = nbaStage->getBlock();
  Block *after = before->splitBlock(nbaStage->getIterator());
  auto newBlock = [&] {
    Block *next = new Block;
    after->getParent()->getBlocks().insert(after->getIterator(), next);
    return next;
  };
  Block *stage = newBlock(), *rewrite = newBlock(), *save = newBlock();
  builder.setInsertionPointToEnd(before);
  cf::CondBranchOp::create(builder, loc, enabled, stage, after);
  builder.setInsertionPointToStart(stage);
  Value values = wholeNBAField(builder, loc, bank, "value");
  Value unknowns =
      twoState ? Value() : wholeNBAField(builder, loc, bank, "unknown");
  Value value = LLVM::LoadOp::create(builder, loc, scalar, source, 1);
  Value unknown;
  if (unknowns)
    unknown = sourceUnknown ? Value(LLVM::LoadOp::create(builder, loc, scalar,
                                                         sourceUnknown, 1))
                            : Value(LLVM::ZeroOp::create(builder, loc, scalar));
  Value validity = wholeNBAField(builder, loc, bank, "valid");
  Value prior = LLVM::LoadOp::create(builder, loc, i32, validity, 4);
  Value pending =
      arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::ne, prior,
                            llvmConstant(builder, loc, i32, 0));
  Block *first = initialChanges.empty() ? save : newBlock();
  cf::CondBranchOp::create(builder, loc, pending, rewrite, first);
  if (first != save) {
    builder.setInsertionPointToStart(first);
    Value changes = wholeNBAField(builder, loc, bank, "transient");
    for (auto [i, delta] : llvm::enumerate(initialChanges))
      LLVM::StoreOp::create(builder, loc, delta,
                            byteGEP(builder, loc, changes, 8 * uint64_t(i)), 8);
    cf::BranchOp::create(builder, loc, save);
  }
  builder.setInsertionPointToStart(rewrite);
  auto difference = [&](Value next, Value address) {
    return LLVM::XOrOp::create(
        builder, loc, next,
        LLVM::LoadOp::create(builder, loc, scalar, address, 8));
  };
  Value delta = difference(value, values);
  if (unknowns)
    delta = LLVM::OrOp::create(builder, loc, delta,
                               difference(unknown, unknowns));
  Value transients = wholeNBAField(builder, loc, bank, "transient");
  Value rewritten = arith::CmpIOp::create(
      builder, loc, arith::CmpIPredicate::eq, prior,
      llvmConstant(builder, loc, i32, TALOS_RT_NBA_WHOLE_REWRITTEN));
  Value storedChanges =
      LLVM::LoadOp::create(builder, loc, scalar, transients, 8);
  Value previousChanges =
      LLVM::SelectOp::create(builder, loc, rewritten, storedChanges,
                             LLVM::ZeroOp::create(builder, loc, scalar));
  LLVM::StoreOp::create(
      builder, loc, LLVM::OrOp::create(builder, loc, delta, previousChanges),
      transients, 8);
  cf::BranchOp::create(builder, loc, save);
  builder.setInsertionPointToStart(save);
  LLVM::StoreOp::create(builder, loc, value, values, 8);
  if (unknowns)
    LLVM::StoreOp::create(builder, loc, unknown, unknowns, 8);
  uint32_t firstState = initialChanges.empty() ? TALOS_RT_NBA_WHOLE_PENDING
                                               : TALOS_RT_NBA_WHOLE_COMPARED;
  Value rewrittenState =
      llvmConstant(builder, loc, i32, TALOS_RT_NBA_WHOLE_REWRITTEN);
  LLVM::StoreOp::create(
      builder, loc,
      LLVM::SelectOp::create(builder, loc, pending, rewrittenState,
                             llvmConstant(builder, loc, i32, firstState)),
      validity, 4);
  markPendingNBARoot(builder, loc, root);
  cf::BranchOp::create(builder, loc, after);
}

namespace {
/// A handle-addressed read of a generated eval body: a scalar
/// schedule.state.load_handle, or the `_bytes` form that writes a buffer.
struct DynamicPlaneLoad {
  Operation *access;
  Value handle;
  schedule::StatePlane plane;
  uint64_t stateBits;
  uint64_t width;

  static std::optional<DynamicPlaneLoad> get(Operation *op) {
    if (auto load = dyn_cast<schedule::NativeStateLoadHandleOp>(op))
      return DynamicPlaneLoad{op, load.getHandle(), load.getPlane(),
                              load.getStateBits(), load.getWidth()};
    if (auto load = dyn_cast<schedule::NativeStateLoadHandleBytesOp>(op))
      return DynamicPlaneLoad{op, load.getHandle(), load.getPlane(),
                              load.getStateBits(), load.getWidth()};
    return std::nullopt;
  }

  /// Replace the read by `value`: the scalar read's result, or what
  /// `builder` stores to the buffer. The read is erased. A store of an iN
  /// leaves the buffer's padding bits unspecified (LLVM LangRef, store), which
  /// the `_bytes` form allows: its buffer is a copy-only value whose readers
  /// read its `width` bits only.
  void replace(OpBuilder &builder, Value value) {
    if (auto load = dyn_cast<schedule::NativeStateLoadHandleOp>(access))
      load.getResult().replaceAllUsesWith(value);
    else
      LLVM::StoreOp::create(
          builder, access->getLoc(), value,
          cast<schedule::NativeStateLoadHandleBytesOp>(access).getBuffer(), 1);
    access->erase();
  }
};
} // namespace

void createSleepNote(ModuleOp module, OpBuilder &builder, Location location,
                     Value simulation, uint32_t actorSlot,
                     uint32_t continuation, bool asleep) {
  constexpr auto entry = NativeRuntimeEntry::ContextNoteGeneratedSleep;
  declareNativeRuntime(module, entry);
  Type i32 = builder.getI32Type();
  LLVM::CallOp::create(
      builder, location, TypeRange{},
      getNativeRuntimeCallee(module.getContext(), entry),
      ValueRange{simulation, llvmConstant(builder, location, i32, actorSlot),
                 llvmConstant(builder, location, i32, continuation),
                 llvmConstant(builder, location, i32, asleep)});
}

void NativeEvalPlanBuilder::emitSleepNotes() {
  // The process a body stands for runs when it runs and waits again when it
  // returns. Processes fused into one body are one actor from here on.
  llvm::StringMap<const NativeDirectFragment *> byBody;
  for (const NativeDirectFragment &direct : directFragments)
    for (StringRef body :
         {StringRef(direct.body), StringRef(direct.twoStateBody)})
      if (!body.empty())
        byBody.try_emplace(body, &direct);
  sim::forEachDesignOp(module, [&](sim::SimFuncOp function) {
    const NativeDirectFragment *fragment = byBody.lookup(function.getSymName());
    if (!fragment)
      return;
    // A process without a generated body stands for itself. The runtime runs
    // it, and it returns when it ends, not when it waits.
    if (function
            .walk([](Operation *operation) {
              return sim::isSuspensionOp(operation) ? WalkResult::interrupt()
                                                    : WalkResult::advance();
            })
            .wasInterrupted())
      return;
    function.walk([&](sim::SimReturnOp exit) {
      // At an Active handoff the process is suspended inside its body and
      // waits for no signal (IEEE 1800-2023 4.5, 9.4.2).
      bool asleep =
          !schedule::has<schedule::Field::EvalHandoffContinuation>(exit);
      OpBuilder b(exit);
      Location at = exit.getLoc();
      Value current = LLVM::LoadOp::create(
          b, at, pointer,
          LLVM::AddressOfOp::create(b, at, pointer, "__talos_current_context"));
      createSleepNote(module, b, at, current, fragment->actorSlot,
                      fragment->continuation, asleep);
    });
  });
}

/// With --debug-check-wakeups: tells the runtime that an assignment to the
/// static signal `state` is left out by its value, where it takes place
/// (`present`) but isn't `needed`. The code after it goes on in a new block, at
/// the insertion point of `builder`.
static void noteNBALeftOut(OpBuilder &builder, Location location,
                           ModuleOp module, Value context, uint32_t state,
                           Value present, Value needed) {
  if (!native::has<native::CheckWakeups>(module))
    return;
  Value leftOut = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ugt, present, needed);
  Block *head = builder.getInsertionBlock();
  Block *after = head->splitBlock(builder.getInsertionPoint());
  Block *note = builder.createBlock(after);
  Value signal = llvmConstant(builder, location, builder.getI32Type(), state);
  LLVM::CallOp::create(
      builder, location, TypeRange{},
      getNativeRuntimeCallee(module.getContext(),
                             NativeRuntimeEntry::ContextNoteNbaLeftOut),
      ValueRange{context, signal});
  cf::BranchOp::create(builder, location, after);
  builder.setInsertionPointToEnd(head);
  cf::CondBranchOp::create(builder, location, leftOut, note, ValueRange{},
                           after, ValueRange{});
  builder.setInsertionPointToStart(after);
}

/// Whether only the generated schedule uses the functions that set ready bits.
/// The runtime then needs no look at the ready sets after a process body that
/// it has run. Any use outside of the bodies of the schedule counts, as a body
/// that a coroutine calls too sets the bits without the coordinator.
template <typename Bodies, typename Fragments>
static bool hasPrivateReadyStores(ModuleOp module, const Bodies &bodies,
                                  const Fragments &directFragments) {
  llvm::StringSet<> setters;
  DenseSet<Operation *> closure;
  SmallVector<StringRef> pending;
  llvm::StringMap<SmallVector<StringRef, 1>> users;
  // An operation uses a function by an inherent attribute, a callee or an
  // address. A discardable one, which has the prefix of its dialect, only
  // describes: the body of a wait, a partition.
  auto forEachUse = [](Operation *op, function_ref<void(StringRef)> use) {
    for (NamedAttribute named : op->getAttrs())
      if (!named.getName().getValue().contains('.'))
        named.getValue().walk(
            [&](SymbolRefAttr ref) { use(ref.getLeafReference().getValue()); });
  };
  for (sim::SimFuncOp function :
       collectGeneratedEvalCallClosure(module, bodies)) {
    closure.insert(function);
    function.walk([&](Operation *op) {
      if (isa<schedule::NativeTransitionOp>(op) ||
          schedule::has<schedule::Field::EvalHandoffContinuation>(op) ||
          schedule::has<schedule::Field::EvalHandoffEnd>(op))
        if (setters.insert(function.getSymName()).second)
          pending.push_back(function.getSymName());
      if (op != function.getOperation())
        forEachUse(op, [&](StringRef name) {
          users[name].push_back(function.getSymName());
        });
    });
  }
  // A function that uses one of them sets the bits as well.
  while (!pending.empty())
    for (StringRef user : users.lookup(pending.pop_back_val()))
      if (setters.insert(user).second)
        pending.push_back(user);
  // Only the coordinator calls the wrapper of a body.
  llvm::StringSet<> wrappers;
  for (const NativeDirectFragment &direct : directFragments)
    for (StringRef name :
         {StringRef(direct.wrapper), StringRef(direct.twoStateWrapper)})
      if (!name.empty())
        wrappers.insert(name);
  for (Operation &op : *module.getBody())
    if (auto symbol = dyn_cast<SymbolOpInterface>(op);
        symbol && wrappers.contains(symbol.getName())) {
      closure.insert(&op);
      setters.insert(symbol.getName());
    }
  bool used = false;
  module.walk<WalkOrder::PreOrder>([&](Operation *op) {
    if (closure.contains(op))
      return WalkResult::skip();
    forEachUse(op, [&](StringRef name) { used |= setters.contains(name); });
    return used ? WalkResult::interrupt() : WalkResult::advance();
  });
  return !used;
}

LogicalResult NativeEvalPlanBuilder::rewriteClockKernelTransitions() {
  // The eval scheduler is a closed generated call graph. Replace scalar
  // transition publication in private eval bodies with direct ingress-bit
  // updates. No actor lookup, continuation validation, subscription scan, or
  // runtime callback remains on this path; records without a generated body
  // are intentionally outside this generated boundary.
  // Fixed generated state transitions are the only way a closed Tier-1 body
  // can reactivate a sensitivity owner before the NBA barrier.  Retain their
  // ranges after replacing the runtime calls so later one-entry NBA staging
  // can prove that its periodic ingress is not written by another eval body.
  if (!clockKernels.empty()) {
    // Resolve the generated body that executes under each compact ready bit.
    // Fusion helpers inherit the identity of their instance coordinator: the
    // coordinator executes the complete group before its ready bit is
    // consumed, so intra-group publications are already represented by its
    // statically ordered body.
    llvm::StringMap<unsigned> directByWrapper;
    llvm::DenseMap<uint32_t, SmallVector<unsigned>> fusionMembers;
    for (auto [index, direct] : llvm::enumerate(directFragments)) {
      directByWrapper.try_emplace(direct.wrapper, index);
      if (direct.fusionGroup != UINT32_MAX)
        fusionMembers[direct.fusionGroup].push_back(index);
    }
    llvm::StringMap<APInt> activeOwnerBits;
    // The bits the coordinator consumes after running a body: its records'
    // bits and the members their coordinators subsume. A wake to one of them
    // is dropped by that consume, so it must not be held past it.
    llvm::StringMap<APInt> consumedOwnerBits;
    DenseMap<std::pair<uint64_t, uint32_t>, std::pair<uint32_t, uint32_t>>
        physicalSourceOwners;
    DenseMap<uint64_t, std::pair<uint32_t, uint32_t>> uniqueCodeUnitOwners;
    DenseSet<uint64_t> ambiguousCodeUnitOwners;
    auto mapActiveBody = [&](StringRef name, uint32_t bit) -> LogicalResult {
      if (name.empty())
        return success();
      activeOwnerBits.try_emplace(name, ownerCount, 0)
          .first->second.setBit(bit);
      return success();
    };
    for (auto [recordIndex, executor] : llvm::enumerate(mergedExecutors)) {
      auto selected = directByWrapper.find(executor);
      if (selected == directByWrapper.end())
        continue;
      const NativeDirectFragment &direct = directFragments[selected->second];
      SmallVector<unsigned, 1> members{selected->second};
      if (direct.instanceCoordinator && direct.fusionGroup != UINT32_MAX)
        members = fusionMembers.lookup(direct.fusionGroup);
      for (unsigned member : members) {
        if (failed(mapActiveBody(directFragments[member].body,
                                 mergedFragments[recordIndex].bit)) ||
            failed(mapActiveBody(directFragments[member].twoStateBody,
                                 mergedFragments[recordIndex].bit)))
          return failure();
        for (StringRef body : {StringRef(directFragments[member].body),
                               StringRef(directFragments[member].twoStateBody)}) {
          if (body.empty())
            continue;
          APInt &consumed =
              consumedOwnerBits.try_emplace(body, ownerCount, 0).first->second;
          consumed.setBit(mergedFragments[recordIndex].bit);
          if (recordIndex < ownerSubsumptionMasks.size() &&
              ownerSubsumptionMasks[recordIndex].getBitWidth() == ownerCount)
            consumed |= ownerSubsumptionMasks[recordIndex];
        }
      }
    }
    // An Active handoff readies the owner of its continuation's body, which
    // runs later in the same Active region (IEEE 1800-2023 4.7). When that
    // activation ends at the actor's wait, the wakes its first body's owner
    // received meanwhile are discarded: a suspended process is not waiting on
    // its event control (4.5, 9.4.2).
    unsigned handoffWakes = 0, handoffDiscards = 0;
    for (sim::SimFuncOp function :
         collectGeneratedEvalCallClosure(module, selectedRawBodies)) {
      WalkResult handoffs = function.walk([&](sim::SimReturnOp exit) {
        FlatSymbolRefAttr body =
            ::talos::schedule::get<
                ::talos::schedule::Field::EvalHandoffContinuation>(exit);
        bool discard = !body;
        if (discard)
          body = ::talos::schedule::get<::talos::schedule::Field::EvalHandoffEnd>(
              exit);
        if (!body)
          return WalkResult::advance();
        auto owners = activeOwnerBits.find(body.getValue());
        if (owners == activeOwnerBits.end() || owners->second.isZero()) {
          exit.emitError("Active handoff body has no generated eval owner");
          return WalkResult::interrupt();
        }
        OpBuilder handoffBuilder(exit);
        updateReadyMask(handoffBuilder, exit.getLoc(),
                        schedule::ReadySet::Ingress, readyLayout,
                        owners->second, discard);
        ++(discard ? handoffDiscards : handoffWakes);
        return WalkResult::advance();
      });
      if (handoffs.wasInterrupted())
        return failure();
    }
    if ((handoffWakes || handoffDiscards) &&
        native::has<native::DebugTiming>(module))
      llvm::errs() << "talos eval handoff exits: wakes=" << handoffWakes
                   << " discards=" << handoffDiscards << '\n';
    // The first unfused direct fragment whose body or two-state body has a
    // given name, in table order.
    llvm::StringMap<std::pair<uint32_t, uint32_t>> bodySourceOwners;
    for (const NativeDirectFragment &direct : directFragments) {
      if (direct.instanceCoordinator)
        continue;
      std::pair<uint32_t, uint32_t> physical{direct.actorSlot,
                                             direct.continuation};
      for (StringRef body :
           {StringRef(direct.body), StringRef(direct.twoStateBody)})
        if (!body.empty())
          bodySourceOwners.try_emplace(body, physical);
      for (uint64_t codeUnit : direct.sourceCodeUnits) {
        physicalSourceOwners.try_emplace(
            std::pair{codeUnit, direct.continuation}, physical);
        auto [found, inserted] =
            uniqueCodeUnitOwners.try_emplace(codeUnit, physical);
        if (!inserted && found->second != physical)
          ambiguousCodeUnitOwners.insert(codeUnit);
      }
    }
    struct GeneratedTransition {
      schedule::NativeTransitionOp call;
      // Shared per body; null when no active owner maps to the body.
      const APInt *activeOwnerMask;
      std::optional<std::pair<uint32_t, uint32_t>> physicalSourceOwner;
      // Shared per body; null when no owner maps to the body.
      const APInt *consumedOwnerMask = nullptr;
    };
    SmallVector<GeneratedTransition> transitions;
    for (sim::SimFuncOp function :
         collectGeneratedEvalCallClosure(module, selectedRawBodies)) {
      auto activeOwner = activeOwnerBits.find(function.getSymName());
      const APInt *activeOwnerMask =
          activeOwner == activeOwnerBits.end() || activeOwner->second.isZero()
              ? nullptr
              : &activeOwner->second;
      auto consumedOwner = consumedOwnerBits.find(function.getSymName());
      const APInt *consumedOwnerMask = consumedOwner == consumedOwnerBits.end()
                                           ? nullptr
                                           : &consumedOwner->second;
      std::optional<std::pair<uint32_t, uint32_t>> bodySourceOwner;
      if (auto found = bodySourceOwners.find(function.getSymName());
          found != bodySourceOwners.end())
        bodySourceOwner = found->second;
      function.walk([&](schedule::NativeTransitionOp call) {
        std::optional<std::pair<uint32_t, uint32_t>> physicalSourceOwner;
        if (auto owner = call.getSourceOwnerAttr()) {
          auto codeUnit = owner.getCodeUnit();
          auto continuation = owner.getContinuation();
          if (codeUnit && continuation && continuation.getInt() > 0 &&
              static_cast<uint64_t>(continuation.getInt()) <= UINT32_MAX) {
            auto exact = physicalSourceOwners.find(
                {codeUnit.getUInt(),
                 static_cast<uint32_t>(continuation.getInt())});
            if (exact != physicalSourceOwners.end())
              physicalSourceOwner = exact->second;
            else if (!ambiguousCodeUnitOwners.contains(codeUnit.getUInt()))
              if (auto unique = uniqueCodeUnitOwners.find(codeUnit.getUInt());
                  unique != uniqueCodeUnitOwners.end())
                physicalSourceOwner = unique->second;
          }
        }
        // LRM 4.6(a), 9.4.2: an unfused generated body has one source
        // process even when its store originated in the entry activation
        // and carries continuation zero. Preserve that process's event-wait
        // identity; do not infer one for shared helpers or coordinators.
        if (!physicalSourceOwner)
          physicalSourceOwner = bodySourceOwner;
        transitions.push_back(
            {call, activeOwnerMask, physicalSourceOwner, consumedOwnerMask});
      });
    }
    privateReadyStores =
        hasPrivateReadyStores(module, selectedRawBodies, directFragments);
    DenseSet<Operation *> projectedSources;
    DenseMap<Operation *, unsigned> wholeChunks, projectedChunks;
    for (auto &entry : wholePublications)
      ++wholeChunks[entry.second];
    DenseSet<uint32_t> mixedRoutes;
    if (native::has<native::ClosedExecutable>(module) &&
        schedule::has<schedule::Field::EvalRuntimeCalendar>(module) &&
        vpi.getMode() == schedule::ComputeVPIMode::Off) {
      for (uint32_t state : staticFanoutPlan.runtimeTransitionStates) {
        bool direct = false, alias = false;
        for (unsigned index : fanoutIndicesOf(state)) {
          uint32_t route = fanoutRoute(fanoutEntries[index]);
          direct |= route == TALOS_RT_FANOUT_DIRECT;
          alias |= route == TALOS_RT_FANOUT_PERIODIC_ALIAS;
        }
        if (direct && !alias)
          mixedRoutes.insert(state);
      }
    }
    llvm::MapVector<Operation *, uint32_t> wholeOwners;
    SmallVector<std::pair<schedule::NativeTransitionOp, uint32_t>>
        ownedPublications;
    // A clocked kernel's direct store performs an NBA update early. The
    // evaluations it causes belong to the NBA region that would perform the
    // update: they may run after every update of that region (IEEE 1800-2023
    // 4.5, 4.6(b), 4.7). Its wakes therefore wait in the held set, which the
    // coordinator merges when the region's updates are complete. Edges are
    // still decided here, at the store (9.4.2).
    llvm::SmallSetVector<int32_t, 16> heldWords;
    // The set a wake goes to: the ingress set, or the held set (created on
    // first use) for an NBA-equivalent store. The held set has the ingress
    // layout, so a held publication is the same ready update and coalesces
    // the same way; its dirty bits tell the coordinator what to merge.
    auto wakeSet = [&](bool held) {
      if (held && !module.lookupSymbol(evalNBAHeldWakesName)) {
        OpBuilder globalBuilder = OpBuilder::atBlockBegin(module.getBody());
        Type type = LLVM::LLVMArrayType::get(i64, readyLayout.storageWords);
        auto global = LLVM::GlobalOp::create(
            globalBuilder, location, type, false, LLVM::Linkage::Internal,
            evalNBAHeldWakesName, Attribute{}, 8);
        Block *initializer = new Block;
        global.getInitializerRegion().push_back(initializer);
        OpBuilder initializerBuilder = OpBuilder::atBlockBegin(initializer);
        LLVM::ReturnOp::create(
            initializerBuilder, location,
            LLVM::ZeroOp::create(initializerBuilder, location, type));
      }
      return held ? schedule::ReadySet::HeldWakes : schedule::ReadySet::Ingress;
    };
    auto publishWake = [&](OpBuilder &wakeBuilder, Location wakeLocation,
                           bool held, unsigned word, Value selected) {
      if (held)
        heldWords.insert(static_cast<int32_t>(word));
      updateEvalReadyWord(wakeBuilder, wakeLocation, wakeSet(held), readyLayout,
                          word, selected);
    };
    auto packedMask = [](uint64_t width) {
      return width >= 64 ? UINT64_MAX : (uint64_t{1} << width) - 1;
    };
    for (const GeneratedTransition &transition : transitions) {
      schedule::NativeTransitionOp call = transition.call;
      const APInt *activeOwnerMask = transition.activeOwnerMask;
      std::optional<std::pair<uint32_t, uint32_t>> physicalSourceOwner =
          transition.physicalSourceOwner;
      bool held = ::talos::schedule::has<
          ::talos::schedule::Field::EvalNbaEquivalentStore>(call);
      // A wake back to the executing owner, or to a member its coordinator
      // subsumes, stays in the ingress set: the coordinator's consume after
      // execution is what drops it.
      const APInt *consumedOwnerMask = transition.consumedOwnerMask;
      auto targetsSource = [&](uint32_t actorSlot, uint32_t continuation,
                               uint32_t bit) {
        return (physicalSourceOwner &&
                *physicalSourceOwner == std::pair{actorSlot, continuation}) ||
               (activeOwnerMask && (*activeOwnerMask)[bit]) ||
               (consumedOwnerMask && (*consumedOwnerMask)[bit]);
      };
      std::optional<uint64_t> staticState = call.getStaticState();
      std::optional<uint64_t> lowBit = constantU64(call.getOffset());
      std::optional<uint64_t> bitWidth = call.getWidth();
      bool hasRuntimeOwnedObserver =
          staticFanoutPlan.runtimeTransitionStates.contains(*staticState);
      if (staticFanoutPlan.runtimeRoutedTransitionStates.contains(*staticState))
        ::talos::schedule::set<
            ::talos::schedule::Field::EvalRuntimeRoutedPublication>(
            call, UnitAttr::get(context));
      if (auto whole = wholePublications.lookup(call)) {
        // Word-level flags feed generated consumers. Computed predicates and
        // runtime waits observe one complete packed assignment, including bits
        // in different words (1800-2023 4.6, 9.4.2).
        if (!physicalSourceOwner)
          return whole->emitError("wide publication has no source actor"),
                 failure();
        wholeOwners.try_emplace(whole, physicalSourceOwner->first);
        hasRuntimeOwnedObserver = false;
      }
      // The ready bits below wake every direct reader. A runtime publication
      // that remains serves the other observers, and names this body as its
      // source, so that the runtime wakes no direct reader a second time.
      auto finishPublication = [&] {
        if (hasRuntimeOwnedObserver)
          ownedPublications.emplace_back(
              call, physicalSourceOwner ? physicalSourceOwner->first
                                        : std::numeric_limits<uint32_t>::max());
        else {
          // A part of a wide publication is reported with the whole.
          if (!wholePublications.lookup(call))
            noteUnreportedWrite(*staticState, TALOS_RT_UNREPORTED_STORE);
          call.erase();
        }
      };
      OpBuilder transitionBuilder(call);
      Value oldValue = call.getOldValue();
      Value oldUnknown = call.getOldUnknown();
      Value newValue = call.getNewValue();
      Value newUnknown = call.getNewUnknown();
      Value valueChanged = arith::XOrIOp::create(
          transitionBuilder, call.getLoc(), oldValue, newValue);
      Value changed = arith::OrIOp::create(
          transitionBuilder, call.getLoc(), valueChanged,
          arith::XOrIOp::create(transitionBuilder, call.getLoc(), oldUnknown,
                                newUnknown));
      if (!lowBit) {
        // An indexed store has a fixed root and a bounded variable lane.
        // Match each observer's physical range without a runtime handle or
        // ready-node lookup. Keep the source owner inactive during its store.
        auto constant = [&](uint64_t value) {
          return llvmConstant(transitionBuilder, call.getLoc(), i64, value);
        };
        auto invert = [&](Value value) {
          return arith::XOrIOp::create(transitionBuilder, call.getLoc(), value,
                                       constant(UINT64_MAX))
              .getResult();
        };
        Value start = call.getOffset();
        Value end = arith::AddIOp::create(transitionBuilder, call.getLoc(),
                                          start, constant(*bitWidth));
        Value oldZero =
            arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                  invert(oldUnknown), invert(oldValue));
        Value oldOne = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                             invert(oldUnknown), oldValue);
        Value newZero =
            arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                  invert(newUnknown), invert(newValue));
        Value newOne = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                             invert(newUnknown), newValue);
        Value posedge = arith::OrIOp::create(
            transitionBuilder, call.getLoc(),
            arith::AndIOp::create(transitionBuilder, call.getLoc(), oldZero,
                                  invert(newZero)),
            arith::AndIOp::create(transitionBuilder, call.getLoc(), oldUnknown,
                                  newOne));
        Value negedge = arith::OrIOp::create(
            transitionBuilder, call.getLoc(),
            arith::AndIOp::create(transitionBuilder, call.getLoc(), oldOne,
                                  invert(newOne)),
            arith::AndIOp::create(transitionBuilder, call.getLoc(), oldUnknown,
                                  newZero));
        // Decide held or ingress per owner bit, as the static branch does.
        llvm::SmallDenseSet<uint32_t, 4> sourceBits;
        if (held)
          for (uint32_t fanoutIndex : fanoutIndicesOf(*staticState)) {
            const talos_rt_static_fanout_entry &entry =
                fanoutEntries[fanoutIndex];
            if (targetsSource(entry.actor_slot, entry.continuation,
                              entry.merged_bit))
              sourceBits.insert(entry.merged_bit);
          }
        for (uint32_t fanoutIndex : fanoutIndicesOf(*staticState)) {
          const talos_rt_static_fanout_entry &entry =
              fanoutEntries[fanoutIndex];
          if (entry.bit_width == 0 ||
              fanoutRoute(entry) != TALOS_RT_FANOUT_DIRECT ||
              entry.kernel >= clockKernels.size())
            continue;
          if ((entry.reserved & TALOS_RT_FANOUT_SUPPRESS_ACTIVE_SELF) != 0) {
            if (physicalSourceOwner &&
                *physicalSourceOwner ==
                    std::pair{entry.actor_slot, entry.continuation})
              continue;
            if (!physicalSourceOwner && activeOwnerMask &&
                (*activeOwnerMask)[entry.merged_bit])
              continue;
            if (!physicalSourceOwner && !activeOwnerMask)
              return call.emitError("dynamic publication has no source owner"),
                     failure();
          }
          Value low = arith::SelectOp::create(
              transitionBuilder, call.getLoc(),
              arith::CmpIOp::create(transitionBuilder, call.getLoc(),
                                    arith::CmpIPredicate::ugt, start,
                                    constant(entry.low_bit)),
              start, constant(entry.low_bit));
          Value high = arith::SelectOp::create(
              transitionBuilder, call.getLoc(),
              arith::CmpIOp::create(transitionBuilder, call.getLoc(),
                                    arith::CmpIPredicate::ult, end,
                                    constant(entry.low_bit + entry.bit_width)),
              end, constant(entry.low_bit + entry.bit_width));
          Value overlaps =
              arith::CmpIOp::create(transitionBuilder, call.getLoc(),
                                    arith::CmpIPredicate::ult, low, high);
          Value shift = arith::SelectOp::create(
              transitionBuilder, call.getLoc(), overlaps,
              arith::SubIOp::create(transitionBuilder, call.getLoc(), low,
                                    start),
              constant(0));
          Value width = arith::SelectOp::create(
              transitionBuilder, call.getLoc(), overlaps,
              arith::SubIOp::create(transitionBuilder, call.getLoc(), high,
                                    low),
              constant(1));
          Value mask = arith::ShRUIOp::create(
              transitionBuilder, call.getLoc(), constant(UINT64_MAX),
              arith::SubIOp::create(transitionBuilder, call.getLoc(),
                                    constant(64), width));
          Value observed = changed;
          if (entry.edge == TALOS_RT_WAIT_CHANGE_TO_BITS)
            observed = arith::XOrIOp::create(transitionBuilder, call.getLoc(),
                                             oldOne, newOne);
          else if (entry.edge == TALOS_RT_WAIT_EDGE_POSEDGE)
            observed = posedge;
          else if (entry.edge == TALOS_RT_WAIT_EDGE_NEGEDGE)
            observed = negedge;
          else if (entry.edge == TALOS_RT_WAIT_EDGE_BOTH)
            observed = arith::OrIOp::create(transitionBuilder, call.getLoc(),
                                            posedge, negedge);
          Value triggered = arith::AndIOp::create(
              transitionBuilder, call.getLoc(), overlaps,
              arith::CmpIOp::create(
                  transitionBuilder, call.getLoc(), arith::CmpIPredicate::ne,
                  arith::AndIOp::create(
                      transitionBuilder, call.getLoc(), mask,
                      arith::ShRUIOp::create(transitionBuilder, call.getLoc(),
                                             observed, shift)),
                  constant(0)));
          Value selected = arith::SelectOp::create(
              transitionBuilder, call.getLoc(), triggered,
              constant(uint64_t{1} << (entry.merged_bit % 64)), constant(0));
          bool entryHeld = held && !sourceBits.contains(entry.merged_bit);
          publishWake(transitionBuilder, call.getLoc(), entryHeld,
                      entry.merged_bit / 64, selected);
        }
        finishPublication();
        continue;
      }
      struct MergedPublication {
        uint32_t bit;
        uint64_t changeMask = 0;
        uint64_t convertedMask = 0;
        uint64_t posedgeMask = 0;
        uint64_t negedgeMask = 0;
        bool toSource = false;
      };
      SmallVector<MergedPublication, 4> publications;
      uint64_t rangeEnd = *lowBit + *bitWidth;
      // A source event control is inactive while its controlled statement is
      // executing. Suppress only the publication back to the current compact
      // owner. Other owners watching the same range must still be activated.
      // The generated coordinator consumes this owner bit on the appropriate
      // side of execution, matching the source logical-process identity
      // without adding a runtime token lookup to the hot path.
      bool needsActiveSelfCheck = false;
      for (uint32_t fanoutIndex : fanoutIndicesOf(*staticState)) {
        const talos_rt_static_fanout_entry &entry = fanoutEntries[fanoutIndex];
        uint64_t overlapLow = std::max(*lowBit, entry.low_bit);
        uint64_t overlapHigh =
            std::min(rangeEnd, entry.low_bit + entry.bit_width);
        if (overlapLow >= overlapHigh)
          continue;
        // Two-state bodies also execute during bootstrap and checkpoint
        // ingress. Their publications must reach owners outside the periodic
        // clock closure, including reset and port-forwarding logic.
        if (fanoutRoute(entry) != TALOS_RT_FANOUT_DIRECT ||
            entry.kernel >= clockKernels.size())
          continue;
        if ((entry.reserved & TALOS_RT_FANOUT_SUPPRESS_ACTIVE_SELF) != 0) {
          if (physicalSourceOwner) {
            if (*physicalSourceOwner ==
                std::pair{entry.actor_slot, entry.continuation})
              continue;
          } else if (!activeOwnerMask) {
            needsActiveSelfCheck = true;
            continue;
          } else if ((*activeOwnerMask)[entry.merged_bit]) {
            continue;
          }
        }
        uint64_t overlapMask = packedMask(overlapHigh - overlapLow)
                               << (overlapLow - *lowBit);
        auto publication = llvm::find_if(
            publications, [&](const MergedPublication &candidate) {
              return candidate.bit == entry.merged_bit;
            });
        if (publication == publications.end()) {
          publications.push_back({entry.merged_bit});
          publication = std::prev(publications.end());
        }
        publication->toSource |= targetsSource(
            entry.actor_slot, entry.continuation, entry.merged_bit);
        if (entry.edge == TALOS_RT_WAIT_CHANGE_TO_BITS)
          publication->convertedMask |= overlapMask;
        else if (entry.edge == TALOS_RT_WAIT_EDGE_POSEDGE)
          publication->posedgeMask |= overlapMask;
        else if (entry.edge == TALOS_RT_WAIT_EDGE_NEGEDGE)
          publication->negedgeMask |= overlapMask;
        else if (entry.edge == TALOS_RT_WAIT_EDGE_BOTH) {
          publication->posedgeMask |= overlapMask;
          publication->negedgeMask |= overlapMask;
        } else {
          publication->changeMask |= overlapMask;
        }
      }
      if (needsActiveSelfCheck)
        continue;
      if (!held && physicalSourceOwner && mixedRoutes.contains(*staticState)) {
        if (auto whole = wholePublications.lookup(call))
          ++projectedChunks[whole];
        else
          projectedSources.insert(call);
      }
      if (publications.empty()) {
        finishPublication();
        continue;
      }
      Value widthMask = llvmConstant(transitionBuilder, call.getLoc(), i64,
                                     packedMask(*bitWidth));
      auto invert = [&](Value value) {
        return arith::XOrIOp::create(transitionBuilder, call.getLoc(), value,
                                     llvmConstant(transitionBuilder,
                                                  call.getLoc(), i64,
                                                  UINT64_MAX))
            .getResult();
      };
      bool needsPosedge = llvm::any_of(publications, [](const auto &entry) {
        return entry.posedgeMask != 0;
      });
      bool needsNegedge = llvm::any_of(publications, [](const auto &entry) {
        return entry.negedgeMask != 0;
      });
      bool needsConverted = llvm::any_of(publications, [](const auto &entry) {
        return entry.convertedMask != 0;
      });
      Value posedge, negedge, converted;
      if (needsPosedge || needsNegedge || needsConverted) {
        Value oldKnown = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                               invert(oldUnknown), widthMask);
        Value newKnown = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                               invert(newUnknown), widthMask);
        Value oldZero = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                              oldKnown, invert(oldValue));
        Value oldOne = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                             oldKnown, oldValue);
        Value newZero = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                              newKnown, invert(newValue));
        Value newOne = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                             newKnown, newValue);
        if (needsConverted)
          converted = arith::XOrIOp::create(transitionBuilder, call.getLoc(),
                                            oldOne, newOne);
        if (needsPosedge) {
          Value fromZero = arith::AndIOp::create(
              transitionBuilder, call.getLoc(), oldZero, invert(newZero));
          posedge = arith::AndIOp::create(
              transitionBuilder, call.getLoc(),
              arith::OrIOp::create(transitionBuilder, call.getLoc(), fromZero,
                                   arith::AndIOp::create(transitionBuilder,
                                                         call.getLoc(),
                                                         oldUnknown, newOne)),
              widthMask);
        }
        if (needsNegedge) {
          Value fromOne = arith::AndIOp::create(
              transitionBuilder, call.getLoc(), oldOne, invert(newOne));
          negedge = arith::AndIOp::create(
              transitionBuilder, call.getLoc(),
              arith::OrIOp::create(transitionBuilder, call.getLoc(), fromOne,
                                   arith::AndIOp::create(transitionBuilder,
                                                         call.getLoc(),
                                                         oldUnknown, newZero)),
              widthMask);
        }
      }
      for (const MergedPublication &publication : publications) {
        Value observed = llvmConstant(transitionBuilder, call.getLoc(), i64, 0);
        auto addObserved = [&](Value edges, uint64_t mask) {
          if (mask == 0)
            return;
          Value masked = arith::AndIOp::create(
              transitionBuilder, call.getLoc(), edges,
              llvmConstant(transitionBuilder, call.getLoc(), i64, mask));
          observed = arith::OrIOp::create(transitionBuilder, call.getLoc(),
                                          observed, masked);
        };
        addObserved(changed, publication.changeMask);
        addObserved(converted, publication.convertedMask);
        addObserved(posedge, publication.posedgeMask);
        addObserved(negedge, publication.negedgeMask);
        Value triggered = arith::CmpIOp::create(
            transitionBuilder, call.getLoc(), arith::CmpIPredicate::ne,
            observed, llvmConstant(transitionBuilder, call.getLoc(), i64, 0));
        bool publicationHeld = held && !publication.toSource;
        Value publicationBit =
            llvmConstant(transitionBuilder, call.getLoc(), i64,
                         uint64_t{1} << (publication.bit % 64));
        Value selected = arith::SelectOp::create(
            transitionBuilder, call.getLoc(), triggered, publicationBit,
            llvmConstant(transitionBuilder, call.getLoc(), i64, 0));
        publishWake(transitionBuilder, call.getLoc(), publicationHeld,
                    publication.bit / 64, selected);
      }
      finishPublication();
    }
    if (!heldWords.empty()) {
      SmallVector<int32_t> words(heldWords.begin(), heldWords.end());
      llvm::sort(words);
      ::talos::schedule::set<::talos::schedule::Field::EvalNbaHeldWords>(
          module.lookupSymbol<LLVM::GlobalOp>(evalNBAHeldWakesName),
          DenseI32ArrayAttr::get(context, words));
    }

    // LRM 4.6(a), 9.4.2: retain runtime waiter delivery at the exact source
    // store, but resolve its inactive source process from the generated plan.
    // This publishes an event without executing the actor at a checkpoint.
    for (auto [call, actorSlot] : ownedPublications) {
      OpBuilder publication(call);
      SmallVector<Value> arguments{
          call.getExecutionContext(),
          llvmConstant(publication, call.getLoc(), i32, actorSlot),
          llvmConstant(publication, call.getLoc(), i32, call.getStaticState()),
          call.getOffset(),
          llvmConstant(publication, call.getLoc(), i64, call.getWidth()),
          call.getOldValue(),
          call.getOldUnknown(),
          call.getNewValue(),
          call.getNewUnknown()};
      auto owned = LLVM::CallOp::create(
          publication, call.getLoc(), TypeRange{},
          SymbolRefAttr::get(
              context,
              projectedSources.contains(call)
                  ? getNativeRuntimeSymbol(
                        NativeRuntimeEntry::SchedulerStaticTransitionProjected)
                  : getNativeRuntimeSymbol(
                        NativeRuntimeEntry::SchedulerStaticTransitionOwned)),
          arguments);
      if (auto routed = ::talos::schedule::get<
              ::talos::schedule::Field::EvalRuntimeRoutedPublication>(call))
        ::talos::schedule::set<
            ::talos::schedule::Field::EvalRuntimeRoutedPublication>(owned,
                                                                    routed);
      call.erase();
    }

    for (auto [op, actor] : wholeOwners)
      lowerNativeHandleTransition(
          op,
          wholeChunks.lookup(op) &&
                  projectedChunks.lookup(op) == wholeChunks.lookup(op)
              ? NativeRuntimeEntry::SchedulerWideTransitionProjected
              : NativeRuntimeEntry::SchedulerWideTransitionOwned,
          actor);
    // Every handle-addressed transition of a generated body is read above.
    // The ones left are runtime calls to the rest of the plan, e.g. a ranked
    // group's closed-body test.
    lowerRankedHandleTransitions(module, stateLayout);

    if (native::has<native::DebugTiming>(module))
      llvm::errs() << "talos projected static publications: scalar="
                   << projectedSources.size()
                   << " wide=" << projectedChunks.size() << '\n';

    // Dynamic writes into a fixed packed root use a generated one-entry NBA
    // latch. This is the common register-file shape: the clock body records
    // offset/value locally and the generated NBA epilogue publishes it after
    // the activation returns, without constructing a runtime NBA object.
    SmallVector<std::pair<schedule::NativeNBAStageOp, bool>> runtimeEscapes;
    ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
        module, [&](sim::SimFuncOp function) {
          if (!isGeneratedEvalBody(function, selectedRawBodies))
            return;
          bool twoState = ::talos::schedule::has<
              ::talos::schedule::Field::EvalSelectedTwoState>(function);
          function.walk([&](schedule::NativeNBAStageOp stage) {
            runtimeEscapes.push_back({stage, twoState});
          });
        });
    for (auto [nbaStage, twoState] : runtimeEscapes) {
      Operation *handleOffsetToErase = nullptr;
      Operation *handleSelectToErase = nullptr;
      {
        uint64_t site = nbaStage.getSite();
        uint64_t width = nbaStage.getWidth();
        auto root = staticNBAPlan.siteRoots.find(site);
        Value handle = nbaStage.getHandle();
        // The proof admits a fixed handle, or an offset of the root under at
        // most one validity guard.
        std::optional<NativeHandleGuard> destinationGuard =
            matchNativeHandleGuard(handle);
        std::optional<NativeHandleOffset> destinationOffset =
            matchNativeHandleOffset(destinationGuard ? destinationGuard->handle
                                                     : handle);
        Value dynamicValid =
            destinationGuard ? destinationGuard->valid : Value{};
        auto proof = dynamicNBAProofs.find(nbaStage.getOperation());
        // Planning proved every stage of the generated eval closure eligible,
        // or kept the runtime fallback and generated no eval body. A stage
        // without an eligible proof here is a planning bug: fail closed.
        if (proof == dynamicNBAProofs.end() || !proof->second.eligible) {
          const DynamicEvalNBAProof emptyProof;
          const DynamicEvalNBAProof &details =
              proof == dynamicNBAProofs.end() ? emptyProof : proof->second;
          auto diagnostic = nbaStage.emitError(
              "runtime-free eval cannot lower dynamic NBA site");
          diagnostic
              << " (site=" << site << ", width=" << width << ", root="
              << (root != staticNBAPlan.siteRoots.end()
                      ? static_cast<uint64_t>(root->second)
                      : UINT64_MAX)
              << ", accumulator="
              << (root != staticNBAPlan.siteRoots.end() &&
                  root->second < staticNBAPlan.generatedAccumulators.size() &&
                  !staticNBAPlan.generatedAccumulators[root->second].empty())
              << ", handle-offset=" << destinationOffset.has_value()
              << ", root-width="
              << (root != staticNBAPlan.siteRoots.end() &&
                          root->second < staticNBAPlan.roots.size()
                      ? staticNBAPlan.roots[root->second].bit_width
                      : 0)
              << ", commit-region=" << details.commitRegion
              << ", periodic-entry="
              << static_cast<bool>(details.periodicRecord)
              << ", exclusive-periodic-ingress="
              << details.exclusivePeriodicIngress
              << ", periodic-ingress-count=" << details.periodicIngressCount
              << ", non-periodic-ingress-count="
              << details.nonPeriodicIngressCount
              << ", periodic-ingress-transition-conflicts="
              << details.periodicIngressTransitionConflicts
              << ", unique-semantic-root-site="
              << details.uniqueSemanticRootSite
              << ", root-site-count=" << details.rootSiteCount
              << ", semantic-root-site-count=" << details.semanticRootSiteCount
              << ", first-root-site=" << details.firstRootSite
              << ", last-root-site=" << details.lastRootSite
              << ", site-once=" << details.siteExecutesAtMostOnce << ")";
          return failure();
        }
        bool orderedWide = orderedNBARoots.contains(root->second);
        bool wideSlots =
            proof->second.periodicWideLatch || proof->second.coalescedWholeRoot;
        uint64_t slotSourceSite = proof->second.coalescedWholeRoot
                                      ? proof->second.firstRootSite
                                      : site;
        handleSelectToErase = destinationGuard ? destinationGuard->op : nullptr;
        handleOffsetToErase =
            destinationOffset ? destinationOffset->op : nullptr;
        OpBuilder nbaBuilder(nbaStage);
        Value dynamicBit =
            destinationOffset
                ? destinationOffset->amount
                : llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, 0);
        // Load record chunk `index` (bits [64 * index, 64 * index + 64)) of
        // the staged payload. A payload of at most 64 bits is one chunk.
        auto loadChunk = [&, &nbaStage = nbaStage](Value payload,
                                                   uint64_t index) -> Value {
          uint64_t chunkWidth = std::min<uint64_t>(64, width - index * 64);
          Value address = index == 0
                              ? payload
                              : byteGEP(nbaBuilder, nbaStage.getLoc(), payload,
                                        index * sizeof(uint64_t));
          // The payload is one store of the staged value: a payload of at
          // most 64 bits loads as the stored type, and a chunk of a wider one
          // is a slice of its bytes.
          if (width > 64)
            return loadByteSlice(nbaBuilder, nbaStage.getLoc(), address,
                                 chunkWidth);
          Value chunk = LLVM::LoadOp::create(
              nbaBuilder, nbaStage.getLoc(),
              IntegerType::get(context, chunkWidth), address, 1);
          return chunkWidth == 64
                     ? chunk
                     : LLVM::ZExtOp::create(nbaBuilder, nbaStage.getLoc(), i64,
                                            chunk)
                           .getResult();
        };
        // A locally promoted executor can still contain four-state literals
        // or values unrelated to its promoted inputs. The NBA ABI, not the
        // enclosing function's domain, determines whether this value carries
        // an unknown plane. ImmediateNBAConversion omits the stage's unknown
        // operand only for a genuinely two-state value.
        bool stagedHasUnknown = static_cast<bool>(nbaStage.getUnknown());
        auto loadUnknownChunk = [&, &nbaStage =
                                        nbaStage](uint64_t index) -> Value {
          return stagedHasUnknown
                     ? loadChunk(nbaStage.getUnknown(), index)
                     : llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, 0);
        };
        // Wide payloads use consecutive fixed slots when the activation
        // count and independent-write proofs hold, otherwise ordered records.
        Value staged64, stagedUnknown64;
        if (width <= 64) {
          staged64 = loadChunk(nbaStage.getValue(), 0);
          stagedUnknown64 = loadUnknownChunk(0);
        }

        // Keep the source value and destination offset from this execution.
        // The ordered wide path records every activation; a one-entry latch
        // would lose intermediate updates from overlapping or repeated sites,
        // contrary to IEEE 1800-2023 4.6 and 10.4.2.
        uint64_t rootWidth = staticNBAPlan.roots[root->second].bit_width;
        Value encodedBase =
            destinationOffset ? destinationOffset->handle : handle;
        uint64_t expectedPrefix =
            TALOS_RT_STABLE_HANDLE_STATIC_TAG |
            (uint64_t{staticNBAPlan.roots[root->second].static_state} << 32);
        Value zero64 = llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, 0);
        Value overlaps, requestedStart;
        APInt constantBase, constantBit;
        if (!dynamicValid &&
            matchPattern(encodedBase, m_ConstantInt(&constantBase)) &&
            matchPattern(dynamicBit, m_ConstantInt(&constantBit))) {
          // A fixed destination: decide here what the code below decides for
          // a computed one.
          uint64_t encoded = constantBase.getZExtValue();
          int64_t base = static_cast<int32_t>(encoded);
          int64_t bit = constantBit.getSExtValue();
          bool inside =
              (encoded & UINT64_C(0xffffffff00000000)) == expectedPrefix &&
              bit > -static_cast<int64_t>(width) - base &&
              bit < static_cast<int64_t>(rootWidth) - base;
          overlaps = llvmConstant(nbaBuilder, nbaStage.getLoc(),
                                  nbaBuilder.getI1Type(), inside);
          requestedStart = llvmConstant(nbaBuilder, nbaStage.getLoc(), i64,
                                        inside ? bit + base : 0);
        } else {
          Value basePrefix = arith::AndIOp::create(
              nbaBuilder, nbaStage.getLoc(), encodedBase,
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64,
                           UINT64_C(0xffffffff00000000)));
          Value baseValid = arith::CmpIOp::create(
              nbaBuilder, nbaStage.getLoc(), arith::CmpIPredicate::eq,
              basePrefix,
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, expectedPrefix));
          Value baseOffset = LLVM::SExtOp::create(
              nbaBuilder, nbaStage.getLoc(), i64,
              LLVM::TruncOp::create(nbaBuilder, nbaStage.getLoc(), i32,
                                    encodedBase));
          // Compare the dynamic amount against base-adjusted bounds instead of
          // first adding it to the signed 32-bit base.  Thus even an extreme
          // representable source index cannot overflow before being rejected.
          Value lower = arith::SubIOp::create(
              nbaBuilder, nbaStage.getLoc(),
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64,
                           -static_cast<int64_t>(width)),
              baseOffset);
          Value upper = arith::SubIOp::create(
              nbaBuilder, nbaStage.getLoc(),
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, rootWidth),
              baseOffset);
          Value aboveLower = arith::CmpIOp::create(
              nbaBuilder, nbaStage.getLoc(), arith::CmpIPredicate::sgt,
              dynamicBit, lower);
          overlaps = arith::AndIOp::create(
              nbaBuilder, nbaStage.getLoc(), aboveLower,
              arith::CmpIOp::create(nbaBuilder, nbaStage.getLoc(),
                                    arith::CmpIPredicate::slt, dynamicBit,
                                    upper));
          overlaps = arith::AndIOp::create(nbaBuilder, nbaStage.getLoc(),
                                           baseValid, overlaps);
          if (dynamicValid)
            overlaps = arith::AndIOp::create(nbaBuilder, nbaStage.getLoc(),
                                             dynamicValid, overlaps);
          Value safeDynamic = arith::SelectOp::create(
              nbaBuilder, nbaStage.getLoc(), overlaps, dynamicBit,
              arith::SubIOp::create(nbaBuilder, nbaStage.getLoc(), zero64,
                                    baseOffset));
          requestedStart = arith::AddIOp::create(nbaBuilder, nbaStage.getLoc(),
                                                 safeDynamic, baseOffset);
        }
        // Compare the entire captured RHS (both planes) before staging its
        // first chunk. In the shared calendar even a one-word ordered record
        // marks its root dirty, so an equal second write still restores the
        // value after an earlier pulse (1800-2023 4.6(b), 9.4.2, 10.4.2).
        auto fixedTarget = staticNBAPlan.siteFixedOffsets.find(site);
        bool readHold = holdsInFIFO(root->second);
        bool ownPending = tracksPending(root->second);
        bool inertCandidate =
            (readHold || width > 64 || sharedCalendar) &&
            (ownPending || !startupRoots.contains(root->second)) &&
            fixedTarget != staticNBAPlan.siteFixedOffsets.end() &&
            (readHold || staticNBAPlan.canDiscardUnchanged(
                             root->second, site, fixedTarget->second, width)) &&
            fixedTarget->second <= rootWidth &&
            width <= rootWidth - fixedTarget->second;
        SmallVector<Value> orderedChunkDifferences;
        Value pendingBeforeCapture;
        if (inertCandidate) {
          Value difference = zero64;
          uint64_t offset = staticNBAPlan.generatedOffsets[root->second] +
                            fixedTarget->second;
          for (uint64_t chunk = 0; chunk < (width + 63) / 64; ++chunk) {
            unsigned bits = std::min<uint64_t>(64, width - chunk * 64);
            Value valueChunk = loadChunk(nbaStage.getValue(), chunk);
            Value delta = buildNativeNBAChange(
                nbaBuilder, nbaStage.getLoc(), offset + chunk * 64, bits,
                valueChunk, loadUnknownChunk(chunk), readHold);
            difference = arith::OrIOp::create(nbaBuilder, nbaStage.getLoc(),
                                              difference, delta);
            if ((!changeBanks[root->second].empty() &&
                 staticNBAPlan.unchangedSafeRoots[root->second]) ||
                (orderedWide && width > 64 &&
                 !atomicOrderedWidth(root->second, width) &&
                 (sharedCalendar || ownPending)))
              orderedChunkDifferences.push_back(delta);
          }
          Value dirty = loadNBAIndex(
              nbaBuilder, nbaStage.getLoc(), schedule::NBAIndex::DirtyRoots,
              root->second / 64, root->second, /*canonicalCapture=*/true);
          Value pending = arith::AndIOp::create(
              nbaBuilder, nbaStage.getLoc(), dirty,
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64,
                           uint64_t{1} << (root->second % 64)));
          if (staticNBAPlan.generatedBesideOrderedQueue)
            pending = addQueuedRoot(nbaBuilder, nbaStage.getLoc(), root->second,
                                    pending);
          if (ownPending) {
            // 4.6(b), 10.4.2: an earlier capture for this root can still
            // produce a pulse. A different FIFO root cannot change its bits.
            // Nor can the generated records of another root; the runtime
            // reports its own pending writes.
            auto loc = nbaStage.getLoc();
            Value word = LLVM::LoadOp::create(
                nbaBuilder, loc, i64, fifoWord(nbaBuilder, loc, root->second),
                8);
            Value mask = llvmConstant(nbaBuilder, loc, i64,
                                      uint64_t{1} << (root->second % 64));
            Value fifo = arith::AndIOp::create(nbaBuilder, loc, word, mask);
            pending = arith::OrIOp::create(nbaBuilder, loc, pending, fifo);
            // Ask the runtime only when its answer can matter: nothing of
            // this root is pending here, and the capture leaves its value
            // unchanged or records only its changed lanes. Otherwise the
            // capture is recorded whole anyway.
            Value ask = arith::CmpIOp::create(
                nbaBuilder, loc, arith::CmpIPredicate::eq, pending, zero64);
            if (orderedChunkDifferences.empty())
              ask = arith::AndIOp::create(
                  nbaBuilder, loc, ask,
                  arith::CmpIOp::create(nbaBuilder, loc,
                                        arith::CmpIPredicate::eq, difference,
                                        zero64));
            Block *before = nbaStage->getBlock();
            Block *join = before->splitBlock(nbaStage->getIterator());
            join->addArgument(i64, loc);
            auto *query = new Block;
            before->getParent()->getBlocks().insert(Region::iterator(join),
                                                    query);
            nbaBuilder.setInsertionPointToEnd(before);
            cf::CondBranchOp::create(nbaBuilder, loc, ask, query, ValueRange{},
                                     join, ValueRange{zero64});
            nbaBuilder.setInsertionPointToStart(query);
            Value runtimePending =
                LLVM::CallOp::create(
                    nbaBuilder, loc, TypeRange{i32},
                    getNativeRuntimeSymbol(
                        NativeRuntimeEntry::EvalNbaRuntimePending),
                    ValueRange{
                        nbaStage.getRuntimeContext(),
                        llvmConstant(
                            nbaBuilder, loc, i32,
                            staticNBAPlan.roots[root->second].static_state)})
                    .getResult();
            cf::BranchOp::create(
                nbaBuilder, loc, join,
                ValueRange{
                    arith::ExtUIOp::create(nbaBuilder, loc, i64,
                                           runtimePending)});
            nbaBuilder.setInsertionPoint(nbaStage);
            pending = arith::OrIOp::create(nbaBuilder, loc, pending,
                                           join->getArgument(0));
          } else if (orderedWide && !sharedCalendar) {
            // A root without its own bit: any queued record may be one of
            // its own.
            pending = arith::OrIOp::create(
                nbaBuilder, nbaStage.getLoc(), pending,
                arith::ExtUIOp::create(
                    nbaBuilder, nbaStage.getLoc(), i64,
                    evalNBAQueueSize(nbaBuilder, nbaStage.getLoc())));
          }
          if (!orderedWide && proof->second.coalescedWholeRoot) {
            // Unlike a once-per-barrier slot, this slot may already contain a
            // different value. An equal-to-current capture must overwrite it.
            // All chunks of a whole-root capture have the same pending state.
            uint64_t firstSite = evalNBAChunkSite(slotSourceSite, 0);
            std::string validName =
                (Twine("__talos_eval_nba_valid_") + Twine(firstSite)).str();
            Value valid = LLVM::LoadOp::create(
                nbaBuilder, nbaStage.getLoc(), i32,
                LLVM::AddressOfOp::create(nbaBuilder, nbaStage.getLoc(),
                                          pointer, validName),
                4);
            pending = arith::OrIOp::create(
                nbaBuilder, nbaStage.getLoc(), pending,
                arith::ExtUIOp::create(nbaBuilder, nbaStage.getLoc(), i64,
                                       valid));
          }
          pendingBeforeCapture = pending;
          Value needed = arith::CmpIOp::create(
              nbaBuilder, nbaStage.getLoc(), arith::CmpIPredicate::ne,
              arith::OrIOp::create(nbaBuilder, nbaStage.getLoc(), difference,
                                   pending),
              zero64);
          noteNBALeftOut(nbaBuilder, nbaStage.getLoc(), module,
                         nbaStage.getRuntimeContext(),
                         staticNBAPlan.roots[root->second].static_state,
                         overlaps, needed);
          overlaps = nbaBuilder.createOrFold<arith::AndIOp>(nbaStage.getLoc(),
                                                            needed, overlaps);
        }
        auto registerOrderedRecord = [&](uint64_t key, uint64_t bits,
                                         uint64_t atomicWidth) {
          if (!dynamicNBAIndices.try_emplace(key, dynamicEvalNBAs.size())
                   .second)
            return;
          DynamicEvalNBA entry{root->second, key, bits};
          entry.queued = true;
          entry.atomicWidth = atomicWidth;
          entry.offsetName = "offset";
          entry.valueName = "value";
          entry.unknownName = "unknown";
          dynamicEvalNBAs.push_back(std::move(entry));
        };
        if (!changeBanks[root->second].empty()) {
          emitWholeNBACapture(nbaBuilder, nbaStage, changeBanks[root->second],
                              root->second, width, overlaps,
                              nbaStage.getValue(), nbaStage.getUnknown(),
                              orderedChunkDifferences, twoStateBanks);
        } else if (orderedWide && width <= 64 &&
                   native::has<native::ReadableEvalState>(module)) {
          // Keep the scalar capture as one operation in every specialized
          // executor. Its FIFO record has exactly the same layout and replay
          // site as a record appended by a source frame (4.6(b), 10.4.2).
          registerOrderedRecord(site, width, 0);
          Location loc = nbaStage.getLoc();
          Block *before = nbaStage->getBlock();
          Block *continuation = before->splitBlock(nbaStage->getIterator());
          auto *capture = new Block;
          before->getParent()->getBlocks().insert(
              Region::iterator(continuation), capture);
          nbaBuilder.setInsertionPointToEnd(before);
          cf::CondBranchOp::create(nbaBuilder, loc, overlaps, capture,
                                   continuation);
          nbaBuilder.setInsertionPointToStart(capture);
          Value queued =
              LLVM::CallOp::create(
                  nbaBuilder, loc, TypeRange{i32},
                  getNativeRuntimeSymbol(
                      NativeRuntimeEntry::EvalNbaCaptureWord),
                  ValueRange{nbaStage.getRuntimeContext(),
                             LLVM::AddressOfOp::create(nbaBuilder, loc, pointer,
                                                       evalNBAQueueName),
                             llvmConstant(nbaBuilder, loc, i64, site),
                             requestedStart, staged64, stagedUnknown64})
                  .getResult();
          if (sharedCalendar || ownPending) {
            auto *mark = new Block;
            before->getParent()->getBlocks().insert(
                Region::iterator(continuation), mark);
            Value ok = arith::CmpIOp::create(
                nbaBuilder, loc, arith::CmpIPredicate::eq, queued,
                llvmConstant(nbaBuilder, loc, i32, TALOS_RT_OK));
            cf::CondBranchOp::create(nbaBuilder, loc, ok, mark, continuation);
            nbaBuilder.setInsertionPointToStart(mark);
            if (sharedCalendar) {
              // The canonical capture and its proof use the same typed indices.
              markPendingNBARoot(nbaBuilder, loc, root->second);
            } else {
              Value at = fifoWord(nbaBuilder, loc, root->second);
              Value prior = LLVM::LoadOp::create(nbaBuilder, loc, i64, at, 8);
              Value mask = llvmConstant(nbaBuilder, loc, i64,
                                        uint64_t{1} << (root->second % 64));
              LLVM::StoreOp::create(
                  nbaBuilder, loc,
                  arith::OrIOp::create(nbaBuilder, loc, prior, mask), at, 8);
            }
          }
          cf::BranchOp::create(nbaBuilder, loc, continuation);
        } else if (orderedWide) {
          uint64_t chunks = (width + 63) / 64;
          auto chunkSite = [&](uint64_t index) {
            return chunks == 1 ? site : evalNBAChunkSite(site, index);
          };
          uint64_t atomicWidth = atomicOrderedWidth(root->second, width);
          bool packed = atomicWidth != 0;
          uint64_t fullRecords =
              packed ? runtime::packedWideNBARecords(chunks) : chunks;
          // Runtime initializers and cold actors can append legacy chunks
          // to the same FIFO. Each layout has its own first-record key.
          for (uint64_t index = 0; index != chunks; ++index)
            registerOrderedRecord(chunkSite(index),
                                  std::min<uint64_t>(64, width - index * 64),
                                  atomicWidth);
          if (packed)
            registerOrderedRecord(runtime::packedWideNBATag | site, width,
                                  atomicWidth);
          // Preserve each activation, including repeated writes to one lane.
          // The hot path is only direct record stores. Storage growth is cold
          // and cannot execute actors or re-enter the scheduler.
          Block *before = nbaStage->getBlock();
          Block *continuation = before->splitBlock(nbaStage->getIterator());
          Region *region = before->getParent();
          auto block = [&]() {
            auto *result = new Block;
            region->getBlocks().insert(Region::iterator(continuation), result);
            return result;
          };
          // Capture one assignment as an ordered group. The earlier root
          // membership decides every sparse lane before this group changes
          // it. Reserve enough space before writing its first record, then
          // publish the new tail and dirty bit once (IEEE 1800-2023 4.6(b),
          // 4.9.4, 10.4.2, lrm-2023.txt:3833,3924-3929,16255-16258).
          // Only the first group on a root can be sparse. Later groups
          // start at lane zero to restore any lanes an earlier assignment
          // overwrote. The publishing drain relies on that restart to
          // distinguish consecutive executions of the same source site.
          Location loc = nbaStage.getLoc();
          Block *check = block(), *grow = block(), *stage = block();
          Block *failed = block();
          nbaBuilder.setInsertionPointToEnd(before);
          cf::CondBranchOp::create(nbaBuilder, loc, overlaps, check,
                                   ValueRange{}, continuation, ValueRange{});
          nbaBuilder.setInsertionPointToStart(check);
          Value size = evalNBAQueueSize(nbaBuilder, loc);
          Value capacity = LLVM::LoadOp::create(
              nbaBuilder, loc, i32, evalNBAQueueField(nbaBuilder, loc, 2), 4);
          SmallVector<Value> selected;
          for (Value difference : orderedChunkDifferences)
            selected.push_back(arith::CmpIOp::create(
                nbaBuilder, loc, arith::CmpIPredicate::ne,
                arith::OrIOp::create(nbaBuilder, loc, difference,
                                     pendingBeforeCapture),
                zero64));
          Value full;
          if (chunks == 1) {
            full = arith::CmpIOp::create(
                nbaBuilder, loc, arith::CmpIPredicate::uge, size, capacity);
          } else {
            Value required = arith::AddIOp::create(
                nbaBuilder, loc,
                arith::ExtUIOp::create(nbaBuilder, loc, i64, size),
                llvmConstant(nbaBuilder, loc, i64, fullRecords));
            full = arith::CmpIOp::create(
                nbaBuilder, loc, arith::CmpIPredicate::ugt, required,
                arith::ExtUIOp::create(nbaBuilder, loc, i64, capacity));
          }
          cf::CondBranchOp::create(nbaBuilder, loc, full, grow, ValueRange{},
                                   stage, ValueRange{});
          nbaBuilder.setInsertionPointToStart(grow);
          SmallVector<Value> growArgs{
              nbaStage.getRuntimeContext(),
              LLVM::AddressOfOp::create(nbaBuilder, loc, pointer,
                                        evalNBAQueueName)};
          StringRef growName =
              getNativeRuntimeSymbol(NativeRuntimeEntry::EvalNbaReserve);
          if (fullRecords > 1) {
            // A sparse capture need not allocate its worst-case size; in
            // particular one live lane can fit at the capacity limit.
            Value count = llvmConstant(nbaBuilder, loc, i32,
                                       selected.empty() ? fullRecords : 0);
            for (Value lane : selected)
              count = arith::AddIOp::create(
                  nbaBuilder, loc, count,
                  arith::ExtUIOp::create(nbaBuilder, loc, i32, lane));
            growArgs.push_back(count);
            growName = getNativeRuntimeSymbol(
                NativeRuntimeEntry::EvalNbaReserveRecords);
          }
          Value status = LLVM::CallOp::create(nbaBuilder, loc, TypeRange{i32},
                                              growName, growArgs)
                             .getResult();
          Value ok = arith::CmpIOp::create(
              nbaBuilder, loc, arith::CmpIPredicate::eq, status,
              llvmConstant(nbaBuilder, loc, i32, TALOS_RT_OK));
          cf::CondBranchOp::create(nbaBuilder, loc, ok, stage, ValueRange{},
                                   failed, ValueRange{});
          nbaBuilder.setInsertionPointToStart(failed);
          LLVM::StoreOp::create(nbaBuilder, loc, status,
                                evalNBAQueueField(nbaBuilder, loc, 3), 4);
          // The queue descriptor is only a cleanup owner. Report allocation
          // failure through the scheduler so a truncated activation cannot
          // appear to complete successfully.
          LLVM::CallOp::create(
              nbaBuilder, loc, TypeRange{},
              getNativeRuntimeCallee(context,
                                     NativeRuntimeEntry::SchedulerFail),
              ValueRange{nbaStage.getRuntimeContext(), status});
          cf::BranchOp::create(nbaBuilder, loc, continuation);
          nbaBuilder.setInsertionPointToStart(stage);
          EvalNBARecords records(nbaBuilder, loc);
          Value cursor = size;
          if (packed) {
            Value first =
                records.at(arith::ExtUIOp::create(nbaBuilder, loc, i64, size));
            records.storeWord(first, 0,
                              llvmConstant(nbaBuilder, loc, i64,
                                           runtime::packedWideNBATag | site));
            records.storeWord(first, 1, requestedStart);
            for (uint64_t lane = 0; lane != chunks; ++lane) {
              records.storeWord(first, 2 + lane,
                                loadChunk(nbaStage.getValue(), lane));
              records.storeWord(first, 2 + chunks + lane,
                                loadUnknownChunk(lane));
            }
          } else {
            for (uint64_t lane = 0; lane < chunks; ++lane) {
              Block *next = nullptr;
              Value recordIndex;
              if (!selected.empty()) {
                Block *store = block();
                next = block();
                next->addArgument(i32, loc);
                cf::CondBranchOp::create(nbaBuilder, loc, selected[lane], store,
                                         ValueRange{}, next,
                                         ValueRange{cursor});
                nbaBuilder.setInsertionPointToStart(store);
                recordIndex =
                    arith::ExtUIOp::create(nbaBuilder, loc, i64, cursor);
              } else {
                recordIndex = arith::AddIOp::create(
                    nbaBuilder, loc,
                    arith::ExtUIOp::create(nbaBuilder, loc, i64, size),
                    llvmConstant(nbaBuilder, loc, i64, lane));
              }
              Value record = records.at(recordIndex);
              Value value =
                  chunks == 1 ? staged64 : loadChunk(nbaStage.getValue(), lane);
              Value unknown =
                  chunks == 1 ? stagedUnknown64 : loadUnknownChunk(lane);
              Value start = arith::AddIOp::create(
                  nbaBuilder, loc, requestedStart,
                  llvmConstant(nbaBuilder, loc, i64, lane * 64));
              for (auto [field, operand] : llvm::enumerate(SmallVector<Value>{
                       llvmConstant(nbaBuilder, loc, i64, chunkSite(lane)),
                       start, value, unknown}))
                records.storeWord(record, field, operand);
              if (next) {
                Value incremented = arith::AddIOp::create(
                    nbaBuilder, loc, cursor,
                    llvmConstant(nbaBuilder, loc, i32, 1));
                cf::BranchOp::create(nbaBuilder, loc, next,
                                     ValueRange{incremented});
                nbaBuilder.setInsertionPointToStart(next);
                cursor = next->getArgument(0);
              }
            }
          }
          if (selected.empty())
            cursor = arith::AddIOp::create(
                nbaBuilder, loc, size,
                llvmConstant(nbaBuilder, loc, i32, fullRecords));
          LLVM::StoreOp::create(nbaBuilder, loc, cursor,
                                evalNBAQueueField(nbaBuilder, loc, 1), 4);
          // The common calendar drains all pending roots in NBA (4.4.2.4).
          if (sharedCalendar)
            markPendingNBARoot(nbaBuilder, loc, root->second);
          else if (ownPending) {
            Value at = fifoWord(nbaBuilder, loc, root->second);
            Value prior = LLVM::LoadOp::create(nbaBuilder, loc, i64, at, 8);
            Value mask = llvmConstant(nbaBuilder, loc, i64,
                                      uint64_t{1} << (root->second % 64));
            LLVM::StoreOp::create(
                nbaBuilder, loc,
                arith::OrIOp::create(nbaBuilder, loc, prior, mask), at, 8);
          }
          cf::BranchOp::create(nbaBuilder, loc, continuation);
        } else if (wideSlots) {
          Block *inertContinuation = nullptr;
          if (inertCandidate) {
            Block *before = nbaStage->getBlock();
            inertContinuation = before->splitBlock(nbaStage->getIterator());
            auto *stage = new Block;
            before->getParent()->getBlocks().insert(
                Region::iterator(inertContinuation), stage);
            nbaBuilder.setInsertionPointToEnd(before);
            cf::CondBranchOp::create(nbaBuilder, nbaStage.getLoc(), overlaps,
                                     stage, ValueRange{}, inertContinuation,
                                     ValueRange{});
            nbaBuilder.setInsertionPointToStart(stage);
          }
          uint64_t chunks = (width + 63) / 64;
          bool runtimeCalendar = ::talos::schedule::has<
              ::talos::schedule::Field::EvalRuntimeCalendar>(module);
          Value validBit = LLVM::ZExtOp::create(nbaBuilder, nbaStage.getLoc(),
                                                i32, overlaps);
          for (uint64_t index = 0; index != chunks; ++index) {
            uint64_t slotSite = chunks == 1
                                    ? slotSourceSite
                                    : evalNBAChunkSite(slotSourceSite, index);
            auto [position, insert] =
                dynamicNBAIndices.try_emplace(slotSite, dynamicEvalNBAs.size());
            if (insert) {
              DynamicEvalNBA entry{root->second, slotSite,
                                   std::min<uint64_t>(64, width - index * 64)};
              // The fixed target of every staging into this slot. A
              // coalesced whole-root slot is shared by the root's sites, each
              // proven to write the whole root from offset 0.
              if (proof->second.coalescedWholeRoot)
                entry.constantOffset = index * 64;
              else if (auto target = staticNBAPlan.siteFixedOffsets.find(site);
                       target != staticNBAPlan.siteFixedOffsets.end())
                entry.constantOffset = target->second + index * 64;
              entry.offsetName =
                  (Twine("__talos_eval_nba_offset_") + Twine(slotSite)).str();
              entry.valueName =
                  (Twine("__talos_eval_nba_value_") + Twine(slotSite)).str();
              entry.unknownName =
                  (Twine("__talos_eval_nba_unknown_") + Twine(slotSite)).str();
              entry.validName =
                  (Twine("__talos_eval_nba_valid_") + Twine(slotSite)).str();
              // Each field's global names its slot and field, so later
              // passes do not recover them from the global's name.
              auto initialOffset = [&](uint64_t offset) -> Attribute {
                return nbaBuilder.getI64IntegerAttr(offset);
              };
              auto makeGlobal = [&, &nbaStage =
                                        nbaStage](StringRef name, Type type,
                                                  unsigned alignment,
                                                  schedule::NBASlotField field,
                                                  Attribute value = {}) {
                OpBuilder globalBuilder =
                    OpBuilder::atBlockBegin(module.getBody());
                auto global = LLVM::GlobalOp::create(
                    globalBuilder, nbaStage.getLoc(), type, false,
                    LLVM::Linkage::Internal, name, value, alignment);
                schedule::set<schedule::Field::NbaSlot>(
                    global,
                    schedule::NBASlotAttr::get(context, slotSite, field));
                if (value)
                  return;
                Block *initializer = new Block;
                global.getInitializerRegion().push_back(initializer);
                OpBuilder initBuilder = OpBuilder::atBlockBegin(initializer);
                LLVM::ReturnOp::create(
                    initBuilder, nbaStage.getLoc(),
                    LLVM::ZeroOp::create(initBuilder, nbaStage.getLoc(), type));
              };
              // The runtime reads a fixed destination too; no staging has to
              // store it.
              makeGlobal(
                  entry.offsetName, i64, 8, schedule::NBASlotField::Offset,
                  entry.constantOffset ? initialOffset(*entry.constantOffset)
                                       : Attribute{});
              makeGlobal(entry.valueName, i64, 8,
                         schedule::NBASlotField::Value);
              makeGlobal(entry.unknownName, i64, 8,
                         schedule::NBASlotField::Unknown);
              makeGlobal(entry.validName, i32, 4,
                         schedule::NBASlotField::Valid);
              makeGlobal(
                  entry.validName + ".transition",
                  LLVM::LLVMArrayType::get(
                      i64, native::get<native::TwoState>(module) ? 2 : 4),
                  8, schedule::NBASlotField::Transition);
              dynamicEvalNBAs.push_back(std::move(entry));
            }
            const auto *existing = &dynamicEvalNBAs[position->second];
            auto storeGlobal = [&, &nbaStage = nbaStage](StringRef name,
                                                         Value value,
                                                         unsigned alignment) {
              LLVM::StoreOp::create(nbaBuilder, nbaStage.getLoc(), value,
                                    LLVM::AddressOfOp::create(nbaBuilder,
                                                              nbaStage.getLoc(),
                                                              pointer, name),
                                    alignment);
            };
            if (!existing->constantOffset) {
              Value chunkStart = requestedStart;
              if (index != 0)
                chunkStart = arith::AddIOp::create(
                    nbaBuilder, nbaStage.getLoc(), requestedStart,
                    llvmConstant(nbaBuilder, nbaStage.getLoc(), i64,
                                 index * 64));
              storeGlobal(existing->offsetName, chunkStart, 8);
            }
            storeGlobal(existing->valueName,
                        chunks == 1 ? staged64
                                    : loadChunk(nbaStage.getValue(), index),
                        8);
            storeGlobal(existing->unknownName,
                        chunks == 1 ? stagedUnknown64 : loadUnknownChunk(index),
                        8);
            storeGlobal(existing->validName, validBit, 4);
          }
          if (!runtimeCalendar) {
            // The coordinator asks whether any slot is valid with one load
            // (evalDynamicNBAPendingName, created with the coordinator plan).
            // A later store of a clear valid word leaves the summary set;
            // that only costs an empty commit.
            Value summary =
                LLVM::AddressOfOp::create(nbaBuilder, nbaStage.getLoc(),
                                          pointer, evalDynamicNBAPendingName);
            Value prior = LLVM::LoadOp::create(nbaBuilder, nbaStage.getLoc(),
                                               i32, summary, 4);
            LLVM::StoreOp::create(nbaBuilder, nbaStage.getLoc(),
                                  arith::OrIOp::create(nbaBuilder,
                                                       nbaStage.getLoc(), prior,
                                                       validBit),
                                  summary, 4);
          } else {
            // Fixed slots share the canonical barrier's sparse root index.
            // No runtime staging call or event allocation is needed.
            uint32_t word = root->second / 64;
            // The fixed-slot ABI retains canonical ownership. Its producer
            // RMW does not query private captures elsewhere in this page
            // (LRM 4.9.4/10.4.2).
            auto setBit = [&, &nbaStage = nbaStage](schedule::NBAIndex index,
                                                    uint32_t word,
                                                    uint64_t mask) {
              Value previous =
                  loadNBAIndex(nbaBuilder, nbaStage.getLoc(), index, word,
                               root->second, /*canonicalCapture=*/true);
              Value selected = arith::SelectOp::create(
                  nbaBuilder, nbaStage.getLoc(), overlaps,
                  llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, mask),
                  zero64);
              storeNBAIndex(nbaBuilder, nbaStage.getLoc(),
                            arith::OrIOp::create(nbaBuilder, nbaStage.getLoc(),
                                                 previous, selected),
                            index, word, root->second,
                            /*canonicalCapture=*/true);
            };
            setBit(schedule::NBAIndex::DirtyRoots, word,
                   uint64_t{1} << (root->second % 64));
            setBit(schedule::NBAIndex::DirtySummary, word / 64,
                   uint64_t{1} << (word % 64));
          }
          if (inertContinuation) {
            cf::BranchOp::create(nbaBuilder, nbaStage.getLoc(),
                                 inertContinuation);
            nbaBuilder.setInsertionPointToStart(inertContinuation);
          }
        } else {
          Value below = arith::CmpIOp::create(nbaBuilder, nbaStage.getLoc(),
                                              arith::CmpIPredicate::slt,
                                              requestedStart, zero64);
          Value start = arith::SelectOp::create(nbaBuilder, nbaStage.getLoc(),
                                                below, zero64, requestedStart);
          Value requestedEnd = arith::AddIOp::create(
              nbaBuilder, nbaStage.getLoc(), requestedStart,
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, width));
          Value rootWidthValue =
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, rootWidth);
          Value above = arith::CmpIOp::create(nbaBuilder, nbaStage.getLoc(),
                                              arith::CmpIPredicate::sgt,
                                              requestedEnd, rootWidthValue);
          Value end =
              arith::SelectOp::create(nbaBuilder, nbaStage.getLoc(), above,
                                      rootWidthValue, requestedEnd);
          Value overlapWidth =
              arith::SubIOp::create(nbaBuilder, nbaStage.getLoc(), end, start);
          Value sourceStart = arith::SubIOp::create(
              nbaBuilder, nbaStage.getLoc(), start, requestedStart);
          Value safeWidth = arith::SelectOp::create(
              nbaBuilder, nbaStage.getLoc(), overlaps, overlapWidth, zero64);
          Value safeSource = arith::SelectOp::create(
              nbaBuilder, nbaStage.getLoc(), overlaps, sourceStart, zero64);
          Value safeDestination = arith::SelectOp::create(
              nbaBuilder, nbaStage.getLoc(), overlaps, start, zero64);
          Value widthIs64 = arith::CmpIOp::create(
              nbaBuilder, nbaStage.getLoc(), arith::CmpIPredicate::eq,
              safeWidth, llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, 64));
          Value maskShift = arith::SelectOp::create(
              nbaBuilder, nbaStage.getLoc(), widthIs64,
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, 63), safeWidth);
          Value lowMask = arith::SubIOp::create(
              nbaBuilder, nbaStage.getLoc(),
              arith::ShLIOp::create(
                  nbaBuilder, nbaStage.getLoc(),
                  llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, 1),
                  maskShift),
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, 1));
          lowMask = arith::SelectOp::create(
              nbaBuilder, nbaStage.getLoc(), widthIs64,
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, UINT64_MAX),
              lowMask);
          Value mask = arith::ShLIOp::create(nbaBuilder, nbaStage.getLoc(),
                                             lowMask, safeDestination);
          auto position = [&, &nbaStage = nbaStage](Value source) {
            return arith::AndIOp::create(
                nbaBuilder, nbaStage.getLoc(),
                arith::ShLIOp::create(
                    nbaBuilder, nbaStage.getLoc(),
                    arith::ShRUIOp::create(nbaBuilder, nbaStage.getLoc(),
                                           source, safeSource),
                    safeDestination),
                mask);
          };
          Value positionedValue = position(staged64);
          Value positionedUnknown = position(stagedUnknown64);
          // A dynamic part select can have a fixed scalar root even when its
          // bit offset is unknown until this activation. Compare the clipped
          // mask at the root's fixed address, including the canonical unknown
          // plane. Only skip if no earlier capture can still overwrite it
          // (IEEE 1800-2023 4.6(b), 10.4.2, 11.5.1).
          Block *afterCapture = nullptr;
          if (!inertCandidate &&
              staticNBAPlan.unchangedSafeRoots[root->second] &&
              schedule::has<schedule::Field::EvalRuntimeCalendar>(module)) {
            Location loc = nbaStage.getLoc();
            Value delta = buildNativeNBAChange(
                nbaBuilder, loc, staticNBAPlan.generatedOffsets[root->second],
                rootWidth, positionedValue, positionedUnknown,
                /*preserveCurrentUnknown=*/true);
            Value changed = arith::AndIOp::create(nbaBuilder, loc, delta, mask);
            Value dirty =
                loadNBAIndex(nbaBuilder, loc, schedule::NBAIndex::DirtyRoots,
                             root->second / 64, root->second,
                             /*canonicalCapture=*/true);
            Value pending = arith::AndIOp::create(
                nbaBuilder, loc, dirty,
                llvmConstant(nbaBuilder, loc, i64,
                             uint64_t{1} << (root->second % 64)));
            if (staticNBAPlan.generatedBesideOrderedQueue)
              pending = addQueuedRoot(nbaBuilder, loc, root->second, pending);
            Value needed = arith::CmpIOp::create(
                nbaBuilder, loc, arith::CmpIPredicate::ne,
                arith::OrIOp::create(nbaBuilder, loc, changed, pending),
                zero64);
            noteNBALeftOut(nbaBuilder, loc, module,
                           nbaStage.getRuntimeContext(),
                           staticNBAPlan.roots[root->second].static_state,
                           overlaps, needed);
            Block *before = nbaBuilder.getInsertionBlock();
            afterCapture = before->splitBlock(nbaStage->getIterator());
            Block *capture = new Block;
            before->getParent()->getBlocks().insert(
                Region::iterator(afterCapture), capture);
            nbaBuilder.setInsertionPointToEnd(before);
            cf::CondBranchOp::create(
                nbaBuilder, loc,
                arith::AndIOp::create(nbaBuilder, loc, overlaps, needed),
                capture, afterCapture);
            nbaBuilder.setInsertionPointToStart(capture);
          }
          if (twoState && stagedHasUnknown) {
            // This runtime ABI capture is becoming generated scalar staging.
            // Preserve the same X/Z handoff as direct packed lowering; a
            // selected two-state body need not have a two-state payload
            // (IEEE 1800-2023 4.9.4, 10.4.2).
            Block *before = nbaBuilder.getInsertionBlock();
            Block *continuation =
                before->splitBlock(nbaBuilder.getInsertionPoint());
            nbaBuilder.setInsertionPointToEnd(before);
            emitGeneratedNBAUnknownHandoff(nbaBuilder, nbaStage.getLoc(),
                                           root->second, positionedUnknown,
                                           continuation);
          }
          Value accumulator = schedule::NativeNBAAccumulatorAddressOp::create(
              nbaBuilder, nbaStage.getLoc(),
              staticNBAPlan.generatedAccumulators[root->second]);
          if (root->second < staticNBAPlan.trackTransients.size() &&
              staticNBAPlan.trackTransients[root->second])
            emitGeneratedNBATransient(nbaBuilder, nbaStage.getLoc(),
                                      accumulator, 0, mask, positionedValue,
                                      positionedUnknown);
          auto mergeField = [&, &nbaStage = nbaStage](NBAField field,
                                                      Value positioned) {
            Value previous = schedule::NativeNBAAccumulatorLoadOp::create(
                nbaBuilder, nbaStage.getLoc(), i64, accumulator, field, 0, 8);
            Value merged = arith::OrIOp::create(
                nbaBuilder, nbaStage.getLoc(),
                arith::AndIOp::create(
                    nbaBuilder, nbaStage.getLoc(), previous,
                    arith::XOrIOp::create(nbaBuilder, nbaStage.getLoc(), mask,
                                          llvmConstant(nbaBuilder,
                                                       nbaStage.getLoc(), i64,
                                                       UINT64_MAX))),
                positioned);
            schedule::NativeNBAAccumulatorStoreOp::create(
                nbaBuilder, nbaStage.getLoc(), merged, accumulator, field, 0,
                8);
          };
          mergeField(NBAField::Value, positionedValue);
          mergeField(NBAField::Unknown, positionedUnknown);
          Value previousMask = schedule::NativeNBAAccumulatorLoadOp::create(
              nbaBuilder, nbaStage.getLoc(), i64, accumulator,
              NBAField::WriteMask, 0, 8);
          schedule::NativeNBAAccumulatorStoreOp::create(
              nbaBuilder, nbaStage.getLoc(),
              arith::OrIOp::create(nbaBuilder, nbaStage.getLoc(), previousMask,
                                   mask),
              accumulator, NBAField::WriteMask, 0, 8);
          Value previousValid = schedule::NativeNBAAccumulatorLoadOp::create(
              nbaBuilder, nbaStage.getLoc(), i32, accumulator, NBAField::Valid,
              0, 4);
          schedule::NativeNBAAccumulatorStoreOp::create(
              nbaBuilder, nbaStage.getLoc(),
              arith::OrIOp::create(nbaBuilder, nbaStage.getLoc(), previousValid,
                                   LLVM::ZExtOp::create(nbaBuilder,
                                                        nbaStage.getLoc(), i32,
                                                        overlaps)),
              accumulator, NBAField::Valid, 0, 4);
          schedule::NativeNBAAccumulatorStoreOp::create(
              nbaBuilder, nbaStage.getLoc(),
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i32,
                           proof->second.commitRegion),
              accumulator, NBAField::ExecRegion, 0, 4);
          uint32_t dirtyWord = root->second / 64;
          Value previousDirty = loadNBAIndex(
              nbaBuilder, nbaStage.getLoc(), schedule::NBAIndex::DirtyRoots,
              dirtyWord, root->second, /*canonicalCapture=*/true);
          Value dirtyBit = arith::SelectOp::create(
              nbaBuilder, nbaStage.getLoc(), overlaps,
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64,
                           uint64_t{1} << (root->second % 64)),
              zero64);
          storeNBAIndex(nbaBuilder, nbaStage.getLoc(),
                        arith::OrIOp::create(nbaBuilder, nbaStage.getLoc(),
                                             previousDirty, dirtyBit),
                        schedule::NBAIndex::DirtyRoots, dirtyWord, root->second,
                        /*canonicalCapture=*/true);
          Value previousSummary = loadNBAIndex(
              nbaBuilder, nbaStage.getLoc(), schedule::NBAIndex::DirtySummary,
              dirtyWord / 64, root->second, /*canonicalCapture=*/true);
          Value summaryBit = arith::SelectOp::create(
              nbaBuilder, nbaStage.getLoc(), overlaps,
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64,
                           uint64_t{1} << (dirtyWord % 64)),
              zero64);
          storeNBAIndex(nbaBuilder, nbaStage.getLoc(),
                        arith::OrIOp::create(nbaBuilder, nbaStage.getLoc(),
                                             previousSummary, summaryBit),
                        schedule::NBAIndex::DirtySummary, dirtyWord / 64,
                        root->second, /*canonicalCapture=*/true);
          if (afterCapture) {
            cf::BranchOp::create(nbaBuilder, nbaStage.getLoc(), afterCapture);
            nbaBuilder.setInsertionPointToStart(afterCapture);
          }
        }
      }
      nbaStage.erase();
      if (handleSelectToErase && handleSelectToErase->use_empty())
        handleSelectToErase->erase();
      if (handleOffsetToErase && handleOffsetToErase->use_empty())
        handleOffsetToErase->erase();
    }
    // Every stage of a generated body is lowered above. A stage the runtime
    // keeps is a runtime call to the rest of the plan, e.g. a ranked group's
    // closed-body test.
    lowerNativeNBAStages(module);
    // Lower a dynamic selection within one proven packed root directly into
    // the canonical state plane. The generic state ABI must decode arbitrary
    // stable handles and consult runtime overlays; a generated eval body has
    // already crossed the clean-state handover and carries a statically known
    // root. Keep the dynamic subscript, its source-language validity guard,
    // and the root bounds check, but do not re-enter the runtime for each
    // register-file read.
    SmallVector<Operation *> dynamicPlaneLoads;
    ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
        module, [&](sim::SimFuncOp function) {
          if (!isGeneratedEvalBody(function, selectedRawBodies))
            return;
          function.walk([&](Operation *op) {
            if (DynamicPlaneLoad::get(op))
              dynamicPlaneLoads.push_back(op);
          });
        });
    for (Operation *dynamicLoad : dynamicPlaneLoads) {
      // Read the access when it is rewritten: replacing an earlier read's
      // value may have replaced its handle.
      DynamicPlaneLoad load = *DynamicPlaneLoad::get(dynamicLoad);
      Operation *access = load.access;
      // The selection below is integer arithmetic of the field's own width, so
      // a field wider than a machine word lowers the same way. Producers size
      // every access by this layout, so a read of another state size comes
      // only from IR they did not produce; it fails closed, as do a select of
      // handles without a guard, a handle without a fixed root and a root out
      // of bounds below. The decoder runs only inside AOT planning, on the
      // native preparation pipeline's analysis, which no test pass rebuilds
      // around edited IR, so no test reaches these errors.
      if (load.stateBits != stateLayout.bitCount)
        return access->emitError(
                   "runtime-free eval cannot lower dynamic state load"),
               failure();
      const uint64_t width = load.width;
      const schedule::StatePlane plane = load.plane;
      // A bit the handle does not name reads as X: 0 in the value plane and 1
      // in the unknown plane (IEEE 1800-2023 7.4.5, 11.5.1).
      const bool unknownPlane = plane == schedule::StatePlane::Unknown;
      auto isKnownZero = [&](uint64_t offset, uint64_t bits) {
        return unknownPlane &&
               isKnownOnEntry(access->getParentOfType<sim::SimFuncOp>(), offset,
                              bits);
      };

      Value handle = load.handle;
      // Incoming handles in a CFG join may only become constants after the
      // state-access conversion has completed. Retry the same finite-handle
      // proof here, under the generated evaluator's clean-state handover.
      OpBuilder selectedBuilder(access);
      if (Value selected = tryLoadSelectedStaticStatePlane(
              selectedBuilder, access->getLoc(), handle,
              selectedBuilder.getIntegerType(width), plane, &stateLayout, true,
              isKnownZero)) {
        load.replace(selectedBuilder, selected);
        continue;
      }
      Value sourceValid;
      Operation *handleSelect = handle.getDefiningOp();
      if (std::optional<NativeHandleGuard> guard =
              matchNativeHandleGuard(handleSelect)) {
        sourceValid = guard->valid;
        handle = guard->handle;
      } else if (isa_and_nonnull<arith::SelectOp, LLVM::SelectOp>(
                     handleSelect)) {
        // Producers state every invalid-index guard as a typed
        // schedule.handle.guard, so a select here merges distinct handles,
        // e.g. after a rewrite of their CFG join. One that the finite-handle
        // proof above did not resolve hides which handle is valid: fail
        // closed.
        return access->emitError(
                   "dynamic state handle has no invalid-handle guard"),
               failure();
      }
      auto owner = access->getParentOfType<sim::SimFuncOp>();
      // Local references, including slices with a handle-offset operation,
      // may survive here only in the retained cold callback copy. Route
      // materialization fractures checkpoint paths afterwards, and the closed
      // call-graph verifier rejects any runtime load still reachable hot.
      // Helper selection also precedes that fracture: a selected ordinary
      // helper may be reachable only from a cold successor of its caller.
      // Predicates themselves never get this deferral.
      const bool deferColdReference =
          owner &&
          !::talos::schedule::has<
              ::talos::schedule::Field::EvalPathKnownPredicate>(owner) &&
          ((!::talos::schedule::has<::talos::schedule::Field::EvalRawCaptures>(
                owner) &&
            ::talos::schedule::has<
                ::talos::schedule::Field::EvalSelectedTwoState>(owner)) ||
           ::talos::schedule::has<schedule::metadata::evalPathGuardedTwoState>(
               owner) ||
           (::talos::schedule::has<
                ::talos::schedule::Field::EvalInheritedTwoStateCheckpoint>(
                owner) &&
            ::talos::schedule::has<schedule::metadata::evalTwoStateVariant>(
                owner)));
      std::optional<NativeHandleOffset> handleOffset =
          matchNativeHandleOffset(handle);
      bool hasOffset = handleOffset.has_value();
      if (!hasOffset && !constantU64(handle)) {
        if (deferColdReference)
          continue;
        if (native::has<native::DebugTiming>(module)) {
          llvm::errs() << "eval load rejection: function="
                       << (owner ? owner.getSymName() : StringRef("?"))
                       << " width=" << width << '\n';
        }
        return access->emitError(
                   "dynamic state load has no fixed-root handle offset"),
               failure();
      }
      // A fixed selection within a dynamically indexed element offsets the
      // element's handle again: offset(offset(root, index), field). Fold the
      // chain down to its constant root, summing the offsets and keeping every
      // level's invalid-index guard; each guard selects the invalid-handle
      // sentinel whose read yields the IEEE 1800-2023 11.5.1 out-of-range
      // value.
      OpBuilder chainBuilder(access);
      // SSA forwarding can expose a fixed handle after state-access lowering
      // has already emitted the general ABI. It is the zero-offset case of
      // the same certified root, independent of its original CFG position.
      Value chainBase = hasOffset ? handleOffset->handle : handle;
      Value dynamicOffset =
          hasOffset ? handleOffset->amount
                    : llvmConstant(chainBuilder, access->getLoc(), i64, 0);
      bool chainedOffsets = false;
      auto requireValid = [&](Value guard) {
        sourceValid =
            sourceValid ? arith::AndIOp::create(chainBuilder, access->getLoc(),
                                                sourceValid, guard)
                              .getResult()
                        : guard;
      };
      NativeHandleChain chain = getNativeHandleChain(chainBase);
      for (const NativeHandleLink &link : chain.links) {
        if (const auto *inner = std::get_if<NativeHandleOffset>(&link)) {
          chainedOffsets = true;
          dynamicOffset = arith::AddIOp::create(chainBuilder, access->getLoc(),
                                                inner->amount, dynamicOffset);
          continue;
        }
        requireValid(std::get<NativeHandleGuard>(link).valid);
      }
      chainBase = chain.root;
      // A common packed view can leave offset(selected-root, constant) after
      // branch canonicalization. Retry the finite-handle proof on the base
      // with that projection, checking each leaf's read and handle bounds.
      // Guards, chained offsets (whose intermediate bounds also matter), and
      // nonconstant offsets keep the path below.
      std::optional<uint64_t> projectedOffset = constantU64(dynamicOffset);
      if (hasOffset && !chainedOffsets && !sourceValid && projectedOffset &&
          *projectedOffset <= uint64_t{INT32_MAX}) {
        if (Value selected = tryLoadSelectedStaticStatePlane(
                chainBuilder, access->getLoc(), chainBase,
                chainBuilder.getIntegerType(width), plane, &stateLayout, true,
                isKnownZero, {}, *projectedOffset)) {
          load.replace(chainBuilder, selected);
          if (handleOffset->op->use_empty())
            handleOffset->op->erase();
          continue;
        }
      }
      std::optional<uint64_t> encodedRoot = constantU64(chainBase);
      talos_rt_stable_handle_v1 decoded{};
      if (!encodedRoot ||
          !talos_rt_stable_handle_decode(*encodedRoot, &decoded) ||
          decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC ||
          (!stateLayout.directHandles.contains(decoded.id) &&
           !stateLayout.guardedHandles.contains(decoded.id))) {
        if (deferColdReference)
          continue;
        auto diagnostic = access->emitError(
            "dynamic state load root is not direct-state certified");
        if (native::has<native::DebugTiming>(module)) {
          diagnostic.attachNote(access->getLoc())
              << "evaluator " << (owner ? owner.getSymName() : StringRef("?"))
              << ", width " << width << ", root " << chainBase;
          if (auto argument = dyn_cast<BlockArgument>(chainBase)) {
            unsigned shown = 0;
            for (BlockOperand &use : argument.getOwner()->getUses()) {
              auto branch = dyn_cast<BranchOpInterface>(use.getOwner());
              if (!branch || ++shown > 4)
                continue;
              auto operands =
                  branch.getSuccessorOperands(use.getOperandNumber());
              if (!operands.isOperandProduced(argument.getArgNumber()))
                diagnostic.attachNote(branch->getLoc())
                    << "incoming root " << operands[argument.getArgNumber()];
            }
          }
        }
        return failure();
      }
      const auto *bound = stateLayout.findBound(decoded.id);
      if (!bound || width > bound->width || decoded.offset < 0 ||
          static_cast<uint64_t>(decoded.offset) > bound->width - width)
        return access->emitError("dynamic state load root is out of bounds"),
               failure();

      OpBuilder loadBuilder(access);
      Location loc = access->getLoc();
      // IEEE 1800-2023 11.5.1 preserves every in-range bit of a partially
      // overhanging packed select and supplies the ordinary invalid-index
      // value only for the remainder.  Accept any overlap here, clamp the
      // physical load into the root, then align and mask it back into the
      // source-language result coordinates.
      int64_t lowerOverlap = -decoded.offset - static_cast<int64_t>(width - 1);
      int64_t upperOverlap =
          static_cast<int64_t>(bound->width - 1) - decoded.offset;
      Value lower = llvmConstant(loadBuilder, loc, i64, lowerOverlap);
      Value upper = llvmConstant(loadBuilder, loc, i64, upperOverlap);
      Value inLower = arith::CmpIOp::create(
          loadBuilder, loc, arith::CmpIPredicate::sge, dynamicOffset, lower);
      Value inUpper = arith::CmpIOp::create(
          loadBuilder, loc, arith::CmpIPredicate::sle, dynamicOffset, upper);
      Value overlaps =
          arith::AndIOp::create(loadBuilder, loc, inLower, inUpper);
      if (sourceValid)
        overlaps =
            arith::AndIOp::create(loadBuilder, loc, sourceValid, overlaps);
      // Select a safe coordinate before the load itself: LLVM select is not a
      // control dependency and an invalid source index must never form an
      // out-of-plane speculative address.
      Value safeDynamic = arith::SelectOp::create(
          loadBuilder, loc, overlaps, dynamicOffset,
          llvmConstant(loadBuilder, loc, i64, -decoded.offset));
      Value requestedStart = arith::AddIOp::create(
          loadBuilder, loc, safeDynamic,
          llvmConstant(loadBuilder, loc, i64, decoded.offset));
      Value zero64 = llvmConstant(loadBuilder, loc, i64, 0);
      Value maximumStart =
          llvmConstant(loadBuilder, loc, i64, bound->width - width);
      Value below = arith::CmpIOp::create(
          loadBuilder, loc, arith::CmpIPredicate::slt, requestedStart, zero64);
      Value above =
          arith::CmpIOp::create(loadBuilder, loc, arith::CmpIPredicate::sgt,
                                requestedStart, maximumStart);
      Value clampedLow = arith::SelectOp::create(loadBuilder, loc, below,
                                                 zero64, requestedStart);
      Value clampedStart = arith::SelectOp::create(loadBuilder, loc, above,
                                                   maximumStart, clampedLow);
      Value sourceBit = arith::AddIOp::create(
          loadBuilder, loc, clampedStart,
          llvmConstant(loadBuilder, loc, i64, bound->offset));
      IntegerType resultType = IntegerType::get(context, width);
      Value loaded;
      if (isKnownZero(bound->offset, bound->width)) {
        // The two-state handover certifies that the unknown bits of this root
        // are zero.  The generated body therefore omits its unknown-plane
        // traffic, but an invalid source-language index must still select the
        // ABI fallback below (all ones for a four-state integral result).
        loaded = arith::ConstantOp::create(
            loadBuilder, loc, resultType,
            loadBuilder.getIntegerAttr(resultType, 0));
      } else {
        Value byteOffset =
            arith::ShRUIOp::create(loadBuilder, loc, sourceBit,
                                   llvmConstant(loadBuilder, loc, i64, 3));
        Value bitOffset =
            arith::AndIOp::create(loadBuilder, loc, sourceBit,
                                  llvmConstant(loadBuilder, loc, i64, 7));
        unsigned spanWidth = static_cast<unsigned>(((width + 14) / 8) * 8);
        IntegerType spanType = IntegerType::get(context, spanWidth);
        Value span = schedule::NativeStateLoadOp::create(
            loadBuilder, loc, spanType, plane, byteOffset, 0, 1);
        Value shift =
            spanWidth < 64
                ? LLVM::TruncOp::create(loadBuilder, loc, spanType, bitOffset)
                      .getResult()
            : spanWidth == 64
                ? bitOffset
                : LLVM::ZExtOp::create(loadBuilder, loc, spanType, bitOffset)
                      .getResult();
        Value shifted = arith::ShRUIOp::create(loadBuilder, loc, span, shift);
        loaded = spanWidth == width ? shifted
                                    : LLVM::TruncOp::create(loadBuilder, loc,
                                                            resultType, shifted)
                                          .getResult();
      }
      APInt fallbackBits =
          unknownPlane ? APInt::getAllOnes(width) : APInt::getZero(width);
      Value lowClip = arith::SelectOp::create(
          loadBuilder, loc, below,
          arith::SubIOp::create(loadBuilder, loc, zero64, requestedStart),
          zero64);
      Value highClip = arith::SelectOp::create(
          loadBuilder, loc, above,
          arith::SubIOp::create(loadBuilder, loc, requestedStart, maximumStart),
          zero64);
      auto resultShift = [&](Value shift) -> Value {
        if (width == 64)
          return shift;
        if (width < 64)
          return LLVM::TruncOp::create(loadBuilder, loc, resultType, shift)
              .getResult();
        return LLVM::ZExtOp::create(loadBuilder, loc, resultType, shift)
            .getResult();
      };
      Value lowShift = resultShift(lowClip);
      Value highShift = resultShift(highClip);
      loaded = arith::ShLIOp::create(loadBuilder, loc, loaded, lowShift);
      loaded = arith::ShRUIOp::create(loadBuilder, loc, loaded, highShift);
      Value widthMask = arith::ConstantOp::create(
          loadBuilder, loc, resultType,
          loadBuilder.getIntegerAttr(resultType, APInt::getAllOnes(width)));
      Value overlapMask =
          arith::ShLIOp::create(loadBuilder, loc, widthMask, lowShift);
      overlapMask =
          arith::ShRUIOp::create(loadBuilder, loc, overlapMask, highShift);
      overlapMask = arith::SelectOp::create(
          loadBuilder, loc, overlaps, overlapMask,
          arith::ConstantOp::create(
              loadBuilder, loc, resultType,
              loadBuilder.getIntegerAttr(resultType, APInt::getZero(width))));
      Value fallbackValue = arith::ConstantOp::create(
          loadBuilder, loc, resultType,
          loadBuilder.getIntegerAttr(resultType, fallbackBits));
      Value kept = arith::AndIOp::create(loadBuilder, loc, loaded, overlapMask);
      Value selected = arith::OrIOp::create(
          loadBuilder, loc, kept,
          arith::AndIOp::create(
              loadBuilder, loc, fallbackValue,
              arith::XOrIOp::create(loadBuilder, loc, overlapMask, widthMask)));
      load.replace(loadBuilder, selected);
      if (handleSelect && handleSelect->use_empty())
        handleSelect->erase();
    }
    // Every handle-addressed access of a generated body is read above. The
    // ones left are runtime calls to the rest of the plan, e.g. a ranked
    // group's closed-body test.
    lowerNativeStateHandleAccesses(module);
    // A fixed lane of a dynamic array element retains the inner encoded
    // handle as the outer slice's base. Inline that pure constant-root offset
    // calculation, including the signed 32-bit handle bounds. The outer NBA
    // guard still rejects invalid array indices and a mismatched root tag.
    ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
        module, [&](sim::SimFuncOp function) {
          if (!isGeneratedEvalBody(function, selectedRawBodies))
            return;
          SmallVector<Operation *> offsets;
          function.walk([&](Operation *op) {
            if (!op->use_empty() && matchNativeHandleOffset(op))
              offsets.push_back(op);
          });
          for (Operation *op : llvm::reverse(offsets)) {
            // Read the operands now: an inner offset may already have been
            // replaced.
            NativeHandleOffset handleOffset = *matchNativeHandleOffset(op);
            Value base = handleOffset.handle;
            auto root = constantU64(getNativeHandleChain(base).root);
            talos_rt_stable_handle_v1 decoded{};
            if (!root || !talos_rt_stable_handle_decode(*root, &decoded) ||
                decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC)
              continue;
            OpBuilder offsetBuilder(op);
            Location loc = op->getLoc();
            auto constant = [&](int64_t value) {
              return llvmConstant(offsetBuilder, loc, i64, value);
            };
            Value amount = handleOffset.amount;
            if (handleOffset.inBounds) {
              Value result =
                  arith::AddIOp::create(offsetBuilder, loc, base, amount);
              op->getResult(0).replaceAllUsesWith(result);
              op->erase();
              continue;
            }
            Value baseOffset = LLVM::SExtOp::create(
                offsetBuilder, loc, i64,
                LLVM::TruncOp::create(offsetBuilder, loc, i32, base));
            Value aboveMin = arith::CmpIOp::create(
                offsetBuilder, loc, arith::CmpIPredicate::sge, amount,
                arith::SubIOp::create(offsetBuilder, loc, constant(INT32_MIN),
                                      baseOffset));
            Value valid = arith::AndIOp::create(
                offsetBuilder, loc, aboveMin,
                arith::CmpIOp::create(
                    offsetBuilder, loc, arith::CmpIPredicate::sle, amount,
                    arith::SubIOp::create(offsetBuilder, loc,
                                          constant(INT32_MAX), baseOffset)));
            valid = arith::AndIOp::create(
                offsetBuilder, loc, valid,
                arith::CmpIOp::create(offsetBuilder, loc,
                                      arith::CmpIPredicate::ne, base,
                                      constant(-1)));
            Value offset =
                arith::AddIOp::create(offsetBuilder, loc, amount, baseOffset);
            offset = arith::AndIOp::create(offsetBuilder, loc, offset,
                                           constant(UINT32_MAX));
            Value encoded = arith::OrIOp::create(
                offsetBuilder, loc, offset,
                constant(*root & UINT64_C(0xffffffff00000000)));
            Value result = arith::SelectOp::create(offsetBuilder, loc, valid,
                                                   encoded, constant(-1));
            op->getResult(0).replaceAllUsesWith(result);
            op->erase();
          }
        });
    // Reference lowering can leave a short chain of now-dead validity selects
    // or guards above a handle offset.  Peel it to a fixed point so the
    // hot-closure verifier sees neither the obsolete runtime call nor its
    // guard plumbing.
    while (true) {
      SmallVector<Operation *> deadHandleOperations;
      ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
          module, [&](sim::SimFuncOp function) {
            if (!isGeneratedEvalBody(function, selectedRawBodies))
              return;
            function.walk([&](Operation *operation) {
              if (!operation->use_empty())
                return;
              if (matchNativeHandleOffset(operation)) {
                deadHandleOperations.push_back(operation);
                return;
              }
              if (!isa<arith::SelectOp, LLVM::SelectOp,
                       schedule::NativeHandleGuardOp>(operation))
                return;
              bool selectsHandleOffset = llvm::any_of(
                  operation->getOperands().drop_front(), [](Value operand) {
                    return matchNativeHandleOffset(operand).has_value();
                  });
              if (selectsHandleOffset)
                deadHandleOperations.push_back(operation);
            });
          });
      if (deadHandleOperations.empty())
        break;
      for (Operation *operation : deadHandleOperations)
        operation->erase();
    }
    // The plan has read every handle chain. The ones left are runtime calls
    // and selects to the rest of the plan, e.g. a ranked group's closed-body
    // test.
    lowerNativeHandleOps(module);
    llvm::SmallDenseSet<uint32_t, 8> dynamicRoots;
    SmallVector<llvm::SmallDenseSet<uint64_t, 4>> dynamicOrigins(
        staticNBAPlan.roots.size());
    for (const DynamicEvalNBA &entry : dynamicEvalNBAs)
      if (!entry.queued &&
          (!(entry.site & evalNBAChunkTag) ||
           evalNBAChunkIndex(entry.site) == 0) &&
          ((!dynamicRoots.insert(entry.rootIndex).second &&
            !staticNBAPlan.independentSiteWrites[entry.rootIndex]) ||
           !dynamicOrigins[entry.rootIndex]
                .insert(staticNBAPlan.siteSemanticOrigins.lookup(
                    entry.site & evalNBASourceMask))
                .second))
        return module.emitError("runtime-free eval has multiple ordered "
                                "dynamic NBA sites for "
                                "one root"),
               failure();
  }
  return success();
}

} // namespace talos::detail
