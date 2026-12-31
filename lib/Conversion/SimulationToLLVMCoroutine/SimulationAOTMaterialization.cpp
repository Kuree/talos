//===- SimulationAOTMaterialization.cpp - Native AOT LLVM plan ------------===//
//
// makeNativeEvalPlan and NativeEvalPlanBuilder::build(), which calls the
// phases in order; the planning phases, the schedule plan, and the member
// helpers several phases use. NativeEvalPlanBuilder.h lists the files that
// hold the other phases.
//
//===----------------------------------------------------------------------===//

#include "NativeEvalPlanBuilder.h"

#include "NativeHandleChain.h"
#include "NativeRuntimeCalls.h"
#include "NativeStateAccess.h"
#include "SimulationAOTPlanning.h"
#include "SimulationEvalNBAQueue.h"
#include "SimulationEvalReadySet.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Conversion/FunctionalCoverageSchemaVerification.h"
#include "talos/Conversion/SimulationToLLVMCoroutine.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"

#include "talos/Conversion/RuntimeToLLVM.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHandle.h"

#include "mlir/Analysis/DataFlow/ConstantPropagationAnalysis.h"
#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/FunctionInterfaces.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/IR/DataLayout.h"

using namespace mlir;

namespace talos::detail {

// The runtime calls the coordinator itself on its own routes: a transient
// handoff while VPI or a procedural force holds the calendar, or a slot the
// runtime runs. An owner that needs a runtime checkpoint returns
// TALOS_RT_AOT_GENERATED_CHECKPOINT with its activation in the checkpoint
// globals, which only generated code reads. Queue it there as the run loop
// does, so the runtime runs the activation (IEEE 1800-2023 4.5, 9.4.2); a
// generated caller the status reaches queues the same activation again. The
// run loop keeps calling the coordinator.
static FailureOr<StringRef> makeRuntimeCoordinatorEntry(ModuleOp module) {
  constexpr StringLiteral name = "__talos_eval_dispatch_entry_v1";
  if (module.lookupSymbol<LLVM::LLVMFuncOp>(name))
    return StringRef(name);
  if (failed(materializeEvalCheckpointHandoffGlobals(module)))
    return failure();
  MLIRContext *context = module.getContext();
  OpBuilder builder = OpBuilder::atBlockEnd(module.getBody());
  Location location = module.getLoc();
  Type pointer = LLVM::LLVMPointerType::get(context);
  Type i32 = builder.getI32Type();
  auto entry = LLVM::LLVMFuncOp::create(
      builder, location, name,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer}, false));
  entry->setAttr("passthrough",
                 builder.getArrayAttr({builder.getStringAttr("noinline"),
                                       builder.getStringAttr("cold")}));
  Block *body = entry.addEntryBlock(builder);
  Block *queue = new Block, *done = new Block;
  entry.getBody().push_back(queue);
  entry.getBody().push_back(done);
  done->addArgument(i32, location);
  builder.setInsertionPointToStart(body);
  Value state = body->getArgument(0), runtime = body->getArgument(1);
  SmallVector<Value> args{state, runtime};
  if (module.lookupSymbol(periodicQuietName))
    args.push_back(llvmConstant(builder, location, builder.getI1Type(), 0));
  Value status =
      LLVM::CallOp::create(builder, location, TypeRange{i32},
                           SymbolRefAttr::get(context, evalDispatchName), args)
          .getResult();
  Value checkpoint = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::eq, status,
      llvmConstant(builder, location, i32, TALOS_RT_AOT_GENERATED_CHECKPOINT));
  cf::CondBranchOp::create(builder, location, checkpoint, queue, ValueRange{},
                           done, ValueRange{status});
  builder.setInsertionPointToStart(queue);
  auto load = [&](StringRef global, Type type, unsigned alignment) -> Value {
    return LLVM::LoadOp::create(
        builder, location, type,
        LLVM::AddressOfOp::create(builder, location, pointer, global),
        alignment);
  };
  Value actor = load(evalCheckpointActorName, i32, 4);
  Value continuation = load(evalCheckpointContinuationName, i32, 4);
  Value callback = load(evalCheckpointCallbackName, pointer, 8);
  Value queued =
      LLVM::CallOp::create(
          builder, location, TypeRange{i32},
          getNativeRuntimeCallee(
              context, NativeRuntimeEntry::SchedulerQueueAotCheckpoint),
          ValueRange{runtime, actor, continuation, callback})
          .getResult();
  Value ok =
      arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq, queued,
                            llvmConstant(builder, location, i32, TALOS_RT_OK));
  Value result = arith::SelectOp::create(builder, location, ok, status, queued);
  cf::BranchOp::create(builder, location, done, ValueRange{result});
  builder.setInsertionPointToStart(done);
  LLVM::ReturnOp::create(builder, location, done->getArgument(0));
  return StringRef(name);
}

ArrayRef<uint32_t> NativeEvalPlanBuilder::fanoutIndicesOf(uint64_t state) {
  auto found = state <= UINT32_MAX
                   ? fanoutIndicesByState.find(static_cast<uint32_t>(state))
                   : fanoutIndicesByState.end();
  return found == fanoutIndicesByState.end() ? ArrayRef<uint32_t>{}
                                             : ArrayRef(found->second);
}

uint64_t NativeEvalPlanBuilder::atomicOrderedWidth(uint32_t root,
                                                   uint64_t width) {
  if (width <= 64 ||
      !schedule::has<schedule::Field::EvalRuntimeCalendar>(module))
    return 0;
  bool observed = staticFanoutPlan.runtimeTransitionStates.contains(
                      staticNBAPlan.roots[root].static_state) ||
                  vpi.getMode() != schedule::ComputeVPIMode::Off ||
                  !native::has<native::ClosedExecutable>(module);
  return observed ? width : 0;
}

bool NativeEvalPlanBuilder::needsPublishingNBACommit() {
  if (vpi.allowsRead())
    return true;
  // The barrier of a shared calendar is the runtime's, which publishes.
  return !schedule::has<schedule::Field::EvalRuntimeCalendar>(module) &&
         llvm::any_of(nbaRoots, [&](const talos_rt_static_nba_root &root) {
           return staticFanoutPlan.runtimeTransitionStates.contains(
               root.static_state);
         });
}

void NativeEvalPlanBuilder::adoptResolvedPlan() {
  nbaRoots = staticNBAPlan.roots;
  nbaSites = staticNBAPlan.sites;
  indexedFanoutEntries = std::move(resolved->fanoutEntries);
  fanoutEntries = indexedFanoutEntries;
  // Publications, clocks and NBA roots each select fanout entries by static
  // state. Index the table once, in table order, rather than scanning every
  // entry per publisher.
  for (auto [index, entry] : llvm::enumerate(fanoutEntries))
    fanoutIndicesByState[entry.static_state].push_back(index);
  clockKernels = std::move(resolved->clockKernels);
  mergedFragments = std::move(resolved->mergedFragments);
  mergedExecutors = std::move(resolved->mergedExecutors);
  mergedTwoStateExecutors = std::move(resolved->mergedTwoStateExecutors);
  mergedPromotionRanges = std::move(resolved->mergedPromotionRanges);
  periodicOwnerBits = std::move(resolved->periodicOwnerBits);
  ownerSubsumptionMasks = std::move(resolved->ownerSubsumptionMasks);
  handoffPredecessorMasks = std::move(resolved->handoffPredecessorMasks);
  // Planning gives deferred owners the highest bits.
  firstDeferredBit =
      static_cast<uint32_t>(llvm::find(resolved->deferredOwners, true) -
                            resolved->deferredOwners.begin());
  nbaTaintWordCount = resolved->nbaTaintWordCount;
  recordNBATaintMasks = std::move(resolved->recordNBATaintMasks);
  nbaTaintedRecords = std::move(resolved->nbaTaintedRecords);
  if (auto inputs =
          schedule::get<schedule::Field::EvalAssertionObservers>(module)) {
    assertionPlanFlags = TALOS_RT_NATIVE_SCHEDULE_ASSERTION_OBSERVERS;
    if (inputs.getValue())
      assertionPlanFlags |= TALOS_RT_NATIVE_SCHEDULE_FORWARDED_ASSERTION_INPUTS;
  }
  ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
      module, [&](sim::SimFuncOp function) {
        prioritySignalHandoff |= ::talos::schedule::has<
            ::talos::schedule::Field::PrioritySignalResume>(function);
      });
  // All implementations of one source site must share a capture: a process
  // can change between its two-state and four-state bodies within a barrier.
  // If any implementation needs the queue/periodic protocol, keep the whole
  // root on that protocol rather than mixing independently committed slots.
  llvm::SmallDenseSet<uint32_t, 8> separateCaptureRoots;
  for (auto &[operation, proof] : dynamicNBAProofs)
    if (!proof.coalescedWholeRoot) {
      separateCaptureRoots.insert(staticNBAPlan.siteRoots.lookup(
          cast<schedule::NativeNBAStageOp>(operation).getSite()));
    }
  llvm::SmallDenseSet<uint32_t, 8> coalescedRoots;
  for (auto &[operation, proof] : dynamicNBAProofs)
    if (proof.coalescedWholeRoot) {
      uint32_t root = staticNBAPlan.siteRoots.lookup(
          cast<schedule::NativeNBAStageOp>(operation).getSite());
      if (separateCaptureRoots.contains(root)) {
        proof.coalescedWholeRoot = false;
        proof.orderedWide = !proof.periodicWideLatch;
      } else {
        coalescedRoots.insert(root);
      }
    }
  if (native::has<native::DebugTiming>(module))
    llvm::errs() << "talos eval coalesced whole-root NBA: roots="
                 << coalescedRoots.size() << '\n';
}

bool NativeEvalPlanBuilder::holdsInFIFO(uint32_t root) {
  return root < staticNBAPlan.readOrderedHoldRoots.size() &&
         staticNBAPlan.readOrderedHoldRoots.test(root) &&
         orderedNBARoots.contains(root);
}

bool NativeEvalPlanBuilder::tracksPending(uint32_t root) {
  return holdsInFIFO(root) ||
         (!sharedCalendar && orderedNBARoots.contains(root) &&
          wideSiteRoots.contains(root) &&
          root < staticNBAPlan.unchangedSafeRoots.size() &&
          staticNBAPlan.unchangedSafeRoots[root]);
}

Value NativeEvalPlanBuilder::fifoWord(OpBuilder &b, Location loc,
                                      uint32_t root) {
  Value base = LLVM::AddressOfOp::create(b, loc, pointer, fifoPendingName);
  return byteGEP(b, loc, base, uint64_t{root / 64} * 8);
}

bool NativeEvalPlanBuilder::ownerMayTaintNBA(unsigned recordIndex) {
  return recordIndex < nbaTaintedRecords.size() &&
         nbaTaintedRecords.test(recordIndex);
}

void NativeEvalPlanBuilder::markOwnerNBATaint(unsigned recordIndex) {
  if (!ownerMayTaintNBA(recordIndex) || nbaTaintWordCount == 0)
    return;
  for (uint32_t word = 0; word != nbaTaintWordCount; ++word) {
    uint64_t mask = recordNBATaintMasks[recordIndex][word];
    if (mask == 0)
      continue;
    Value old = loadMaskWord(builder, location,
                             schedule::EvalMask::StepFourStateNBARoots, word);
    storeMaskWord(
        builder, location,
        arith::OrIOp::create(builder, location, old,
                             llvmConstant(builder, location, i64, mask)),
        schedule::EvalMask::StepFourStateNBARoots, word);
  }
}

void NativeEvalPlanBuilder::planOrderedNBARootsAndBanks() {
  for (auto &[operation, proof] : dynamicNBAProofs)
    if (proof.orderedWide) {
      orderedNBARoots.insert(staticNBAPlan.siteRoots.lookup(
          cast<schedule::NativeNBAStageOp>(operation).getSite()));
    }
  // Every implementation and cold source site of a whole-value bank
  // captures the same complete root. A dynamic selection or a different
  // destination retains the ordered queue for that entire root.
  changeBanks = SmallVector<std::string>(nbaRoots.size());
  llvm::SmallDenseSet<uint32_t, 8> bankCandidates;
  for (uint32_t root : orderedNBARoots)
    if (dataLayout.isLittleEndian() &&
        root < staticNBAPlan.wholeChangeBanks.size() &&
        staticNBAPlan.wholeChangeBanks[root] &&
        staticNBAPlan.generatedAccumulators[root].empty())
      bankCandidates.insert(root);
  for (auto &[operation, proof] : dynamicNBAProofs) {
    auto stage = cast<schedule::NativeNBAStageOp>(operation);
    auto root = staticNBAPlan.siteRoots.find(stage.getSite());
    if (root == staticNBAPlan.siteRoots.end() ||
        !bankCandidates.contains(root->second))
      continue;
    const auto &target = nbaRoots[root->second];
    auto handle = constantU64(stage.getHandle());
    if (!proof.eligible || stage.getWidth() != target.bit_width ||
        handle != talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_STATIC,
                                                target.static_state, 0))
      bankCandidates.erase(root->second);
  }
  OpBuilder bankBuilder = OpBuilder::atBlockBegin(module.getBody());
  // A two-state bank has no X/Z words (makeWholeNBASlot).
  twoStateBanks = native::has<native::TwoState>(module);
  for (unsigned root = 0; root < changeBanks.size(); ++root) {
    if (!bankCandidates.contains(root))
      continue;
    orderedNBARoots.erase(root);
    changeBanks[root] =
        (Twine("__talos_eval_nba_change_bank_") + Twine(root)).str();
    uint64_t words = (nbaRoots[root].bit_width + 63) / 64;
    auto word = bankBuilder.getI64Type();
    auto array = LLVM::LLVMArrayType::get(word, words);
    for (StringRef suffix :
         {"value", "unknown", "transient", "valid", "offset"}) {
      if (twoStateBanks && suffix == "unknown")
        continue;
      Type type = suffix == "valid"    ? Type(bankBuilder.getI32Type())
                  : suffix == "offset" ? Type(word)
                                       : Type(array);
      auto global = LLVM::GlobalOp::create(
          bankBuilder, location, type, false, LLVM::Linkage::Internal,
          (Twine(changeBanks[root]) + "." + suffix).str(), Attribute{}, 8);
      Block *init = new Block;
      global.getInitializerRegion().push_back(init);
      OpBuilder b = OpBuilder::atBlockBegin(init);
      LLVM::ReturnOp::create(b, location,
                             LLVM::ZeroOp::create(b, location, type));
    }
  }
  if (native::has<native::DebugTiming>(module))
    llvm::errs() << "talos whole-value change banks: roots="
                 << bankCandidates.size() << '\n';
  hasOrderedNBA = !orderedNBARoots.empty();
  // The ordered queue keeps every update of its roots.
  module.walk([&](schedule::NativeNBAStageOp stage) {
    auto root = staticNBAPlan.siteRoots.find(stage.getSite());
    if (root != staticNBAPlan.siteRoots.end() &&
        orderedNBARoots.contains(root->second))
      stage.setSeparateEvent(false);
  });
  sharedCalendar = schedule::has<schedule::Field::EvalRuntimeCalendar>(module);
  for (const talos_rt_static_nba_site &site : staticNBAPlan.sites)
    if (auto width = staticNBAPlan.siteWidths.find(site.site);
        width != staticNBAPlan.siteWidths.end() && width->second > 64)
      wideSiteRoots.insert(site.root);
  trackFIFO = llvm::any_of(
      orderedNBARoots, [this](uint32_t root) { return tracksPending(root); });
  // Outside the shared calendar a startup NBA commits through the runtime
  // barrier (NativeStaticNBAPlan::startupOrigins). On the runtime's slow path
  // it sets no dirty bit, so only the runtime query sees it pending: drop an
  // unchanged capture of its root only where that query runs (LRM 4.6(b)).
  if (!sharedCalendar)
    for (const talos_rt_static_nba_site &site : staticNBAPlan.sites) {
      auto origin = staticNBAPlan.siteSemanticOrigins.find(site.site);
      if (staticNBAPlan.startupOrigins.contains(
              origin == staticNBAPlan.siteSemanticOrigins.end()
                  ? site.site
                  : origin->second))
        startupRoots.insert(site.root);
    }
  fifoWords = (nbaRoots.size() + 63) / 64;
  if (hasOrderedNBA) {
    OpBuilder globals = OpBuilder::atBlockBegin(module.getBody());
    auto makeZero = [&](StringRef name, Type type) {
      auto global =
          LLVM::GlobalOp::create(globals, location, type, false,
                                 LLVM::Linkage::Internal, name, Attribute{}, 8);
      Block *init = new Block;
      global.getInitializerRegion().push_back(init);
      OpBuilder initBuilder = OpBuilder::atBlockBegin(init);
      LLVM::ReturnOp::create(initBuilder, location,
                             LLVM::ZeroOp::create(initBuilder, location, type));
    };
    makeZero(evalNBAQueueName, LLVM::LLVMStructType::getLiteral(
                                   context, {pointer, i32, i32, i32}));
    if (trackFIFO) {
      makeZero(fifoPendingName, LLVM::LLVMArrayType::get(i64, fifoWords));
      declareNativeRuntime(module, NativeRuntimeEntry::EvalNbaRuntimePending);
    }
    if (native::has<native::ReadableEvalState>(module))
      declareNativeRuntime(module, NativeRuntimeEntry::EvalNbaCaptureWord);
    declareNativeRuntime(module, NativeRuntimeEntry::EvalNbaReserve);
    declareNativeRuntime(module, NativeRuntimeEntry::EvalNbaReserveRecords);
  }
  for (const NativeDirectFragment &direct : directFragments)
    if (direct.tier2Convergence || direct.handoffContinuation)
      for (StringRef name :
           {StringRef(direct.wrapper), StringRef(direct.twoStateWrapper)})
        if (!name.empty())
          if (auto function = executorSymbols->lookup<LLVM::LLVMFuncOp>(name)) {
            if (direct.tier2Convergence)
              ::talos::schedule::set<schedule::metadata::evalTier2Convergence>(
                  function, UnitAttr::get(context));
            if (direct.handoffContinuation)
              ::talos::schedule::set<schedule::Field::EvalHandoffOwner>(
                  function, UnitAttr::get(context));
          }
}

// The NBA root an operation stages without its ordered queue: a runtime call
// that merges into the root's accumulator or appends to the generic queue, or
// a generated write of the accumulator's dirty bit.
static std::optional<uint32_t>
getUnqueuedNBARoot(Operation *op,
                   const llvm::DenseMap<uint32_t, uint32_t> &rootsByState) {
  if (auto index = dyn_cast<schedule::NativeNBAIndexStoreOp>(op)) {
    if (index.getIndex() == schedule::NBAIndex::DirtyRoots && index.getRoot())
      return *index.getRoot();
    return std::nullopt;
  }
  auto call = dyn_cast<LLVM::CallOp>(op);
  if (!call)
    return std::nullopt;
  if (callsNativeRuntime(op, NativeRuntimeEntry::StaticNbaClaim) ||
      callsNativeRuntime(op, NativeRuntimeEntry::StaticNbaStageWide)) {
    auto root = constantU64(call.getArgOperands()[1]);
    return root ? std::optional<uint32_t>(*root) : std::nullopt;
  }
  if (!callsNativeRuntime(op, NativeRuntimeEntry::SchedulerPackedSliceNba) &&
      !callsNativeRuntime(op, NativeRuntimeEntry::SchedulerNba) &&
      !callsNativeRuntime(op, NativeRuntimeEntry::SchedulerNbaScalar) &&
      !callsNativeRuntime(op, NativeRuntimeEntry::SchedulerNbaIfChanged))
    return std::nullopt;
  auto handle =
      constantU64(getNativeHandleChain(call.getArgOperands()[4]).root);
  talos_rt_stable_handle_v1 decoded{};
  if (!handle || !talos_rt_stable_handle_decode(*handle, &decoded) ||
      decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC)
    return std::nullopt;
  auto root = rootsByState.find(decoded.id);
  return root == rootsByState.end() ? std::nullopt
                                    : std::optional<uint32_t>(root->second);
}

LogicalResult NativeEvalPlanBuilder::verifyOrderedNBAStages() {
  // The NBA barrier drains the ordered queue before it commits anything else,
  // so an update of an ordered root staged elsewhere would lose its place in
  // the execution order (IEEE 1800-2023 4.6(b), 10.4.2). Under the shared
  // calendar runtime actors stage beside generated ones, and every stage of
  // such a root must therefore still be typed here. Otherwise a startup process
  // does so before the first generated stage
  // (NativeStaticNBAPlan::startupOrigins), and the source process of a body
  // through the runtime, which first takes over what the queue holds.
  if (orderedNBARoots.empty() || !sharedCalendar)
    return success();
  llvm::DenseMap<uint32_t, uint32_t> rootsByState;
  for (auto [index, root] : llvm::enumerate(nbaRoots))
    rootsByState.try_emplace(root.static_state, index);
  llvm::DenseMap<Operation *, llvm::DenseSet<Block *>> unreachableByFunc;
  auto isReachable = [&](Operation *op) -> bool {
    auto function = op->getParentOfType<FunctionOpInterface>();
    if (!function || function.isExternal())
      return true;
    Region &body = function.getFunctionBody();
    if (body.empty())
      return true;
    auto entry = unreachableByFunc.try_emplace(function.getOperation());
    llvm::DenseSet<Block *> &unreachable = entry.first->second;
    if (entry.second) {
      DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
      solver.load<dataflow::DeadCodeAnalysis>();
      solver.load<dataflow::SparseConstantPropagation>();
      bool solved = succeeded(solver.initializeAndRun(function));
      auto constantInt = [&](Value value) -> std::optional<APInt> {
        APInt bits;
        if (matchPattern(value, m_ConstantInt(&bits)))
          return bits;
        if (solved)
          if (auto *lattice =
                  solver
                      .lookupState<dataflow::Lattice<dataflow::ConstantValue>>(
                          value))
            if (!lattice->getValue().isUninitialized())
              if (auto attr = dyn_cast_or_null<IntegerAttr>(
                      lattice->getValue().getConstantValue()))
                return attr.getValue();
        return std::nullopt;
      };
      llvm::DenseSet<Block *> reachable;
      SmallVector<Block *> worklist{&body.front()};
      reachable.insert(&body.front());
      while (!worklist.empty()) {
        Block *block = worklist.pop_back_val();
        auto enqueue = [&](Block *successor) {
          if (successor && reachable.insert(successor).second)
            worklist.push_back(successor);
        };
        Operation *terminator = block->getTerminator();
        if (!terminator)
          continue;
        if (auto branch = dyn_cast<cf::CondBranchOp>(terminator)) {
          if (auto cond = constantInt(branch.getCondition()))
            enqueue(!cond->isZero() ? branch.getTrueDest()
                                    : branch.getFalseDest());
          else {
            enqueue(branch.getTrueDest());
            enqueue(branch.getFalseDest());
          }
          continue;
        }
        if (auto branch = dyn_cast<LLVM::CondBrOp>(terminator)) {
          if (auto cond = constantInt(branch.getCondition()))
            enqueue(!cond->isZero() ? branch.getTrueDest()
                                    : branch.getFalseDest());
          else {
            enqueue(branch.getTrueDest());
            enqueue(branch.getFalseDest());
          }
          continue;
        }
        if (auto sw = dyn_cast<cf::SwitchOp>(terminator)) {
          if (auto key = constantInt(sw.getFlag())) {
            Block *target = sw.getDefaultDestination();
            if (auto values = sw.getCaseValues())
              for (auto [value, dest] :
                   llvm::zip_equal(*values, sw.getCaseDestinations()))
                if (value == *key) {
                  target = dest;
                  break;
                }
            enqueue(target);
          } else {
            for (Block *successor : terminator->getSuccessors())
              enqueue(successor);
          }
          continue;
        }
        if (auto sw = dyn_cast<LLVM::SwitchOp>(terminator)) {
          if (auto key = constantInt(sw.getValue())) {
            Block *target = sw.getDefaultDestination();
            if (auto values = sw.getCaseValues())
              for (auto [value, dest] :
                   llvm::zip_equal(*values, sw.getCaseDestinations()))
                if (value == *key) {
                  target = dest;
                  break;
                }
            enqueue(target);
          } else {
            for (Block *successor : terminator->getSuccessors())
              enqueue(successor);
          }
          continue;
        }
        for (Block *successor : terminator->getSuccessors())
          enqueue(successor);
      }
      for (Block &block : body)
        if (!reachable.contains(&block))
          unreachable.insert(&block);
      if (solved) {
        auto *entryLive = solver.lookupState<dataflow::Executable>(
            solver.getProgramPointBefore(&body.front()));
        if (entryLive && entryLive->isLive()) {
          function.walk([&](Operation *nested) {
            if (!isa<RegionBranchOpInterface>(nested))
              return;
            for (Region &region : nested->getRegions())
              for (Block &block : region) {
                auto *state = solver.lookupState<dataflow::Executable>(
                    solver.getProgramPointBefore(&block));
                if (!state || !state->isLive())
                  unreachable.insert(&block);
              }
          });
        }
      }
    }
    for (Block *block = op->getBlock(); block;
         block = block->getParentOp() ? block->getParentOp()->getBlock()
                                      : nullptr)
      if (unreachable.contains(block))
        return false;
    return true;
  };
  WalkResult walked = module.walk([&](Operation *op) {
    auto root = getUnqueuedNBARoot(op, rootsByState);
    if (!root || !orderedNBARoots.contains(*root) || !isReachable(op))
      return WalkResult::advance();
    op->emitError("internal error: this nonblocking assignment bypasses the "
                  "ordered queue of NBA root ")
        << *root;
    return WalkResult::interrupt();
  });
  return failure(walked.wasInterrupted());
}

LogicalResult NativeEvalPlanBuilder::decideScheduleModes() {
  // Static time/region control and exact actor fanout are independent of VPI
  // reads. Writable VPI hands dirty roots and the affected event slot to the
  // existing guarded state/control paths; the exact dependency table remains
  // valid and can continue to wake native actors without subscriptions.
  closedEvalSchedule = fullyStatic || staticEvalIsland;
  staticControlEnabled =
      enableStaticControl && closedEvalSchedule && vpi.hasComputeGraph();
  staticFanoutEnabled = enableStaticFanout && staticFanoutPlan.exact &&
                        closedEvalSchedule && vpi.hasComputeGraph();
  guardedFanoutEnabled = !staticFanoutEnabled && staticFanoutPlan.exact &&
                         closedEvalSchedule && vpi.hasComputeGraph();
  guardedSpecializationEnabled =
      vpi.requiresPublicationGuards() && (enableDirectState || enableStaticNBA);
  cleanSuperstepEnabled = enableCleanSuperstep && staticControlEnabled &&
                          staticFanoutPlan.exact && closedEvalSchedule;
  // Retain direct kernels only for a certified complete schedule or a closed
  // eval island. Other hybrid/guarded schedules keep the same fanout metadata
  // but use its exact compute-node fallback identities transactionally.
  if (!cleanSuperstepEnabled) {
    clockKernels.clear();
    mergedFragments.clear();
    mergedExecutors.clear();
    mergedTwoStateExecutors.clear();
    mergedPromotionRanges.clear();
    handoffPredecessorMasks.clear();
    for (talos_rt_static_fanout_entry &entry : indexedFanoutEntries) {
      entry.kernel = 0;
      entry.merged_bit = 0;
    }
  }
  if (auto image = runtime::get<runtime::BytecodeImage>(module)) {
    ArrayRef<int8_t> bytes = image.asArrayRef();
    if (bytes.size() < 40)
      return module.emitError("embedded bytecode checksum is truncated");
    for (unsigned byte = 0; byte != 8; ++byte)
      graphLayoutChecksum |= uint64_t{static_cast<uint8_t>(bytes[32 + byte])}
                             << (byte * 8);
  }
  return success();
}

void NativeEvalPlanBuilder::noteUnreportedWrite(uint32_t state, uint32_t path) {
  if (native::has<native::CheckWakeups>(module) &&
      schedule::has<schedule::Field::EvalRuntimeCalendar>(module))
    unreportedWrites[state] |= path;
}

void NativeEvalPlanBuilder::emitUnreportedWrites() {
  sim::forEachDesignOp(module, [&](sim::SimFuncOp function) {
    if (auto roots = native::get<native::NoTransitionRoots>(function))
      for (int32_t state : roots.asArrayRef())
        noteUnreportedWrite(static_cast<uint32_t>(state),
                            TALOS_RT_UNREPORTED_STORE);
    if (auto roots = native::get<native::UnreportedStoreRoots>(function))
      for (int32_t state : roots.asArrayRef())
        noteUnreportedWrite(static_cast<uint32_t>(state),
                            TALOS_RT_UNREPORTED_STORE);
  });
  for (auto [index, root] : llvm::enumerate(nbaRoots)) {
    if (!staticNBAPlan.wholeChangeBanks[index] &&
        !staticNBAPlan.barrierChangeRoots[index])
      continue;
    const bool keepsChanges = staticNBAPlan.wholeChangeBanks[index] ||
                              staticNBAPlan.trackTransients[index] ||
                              staticNBAPlan.mergeExemptRoots[index];
    noteUnreportedWrite(root.static_state,
                        keepsChanges ? TALOS_RT_UNREPORTED_MERGE
                                     : TALOS_RT_UNREPORTED_MERGE_LOSSY);
  }
  if (unreportedWrites.empty())
    return;
  llvm::sort(unreportedWrites,
             [](const auto &lhs, const auto &rhs) { return lhs < rhs; });
  auto rowType = LLVM::LLVMStructType::getLiteral(context, {i32, i32});
  SmallVector<Attribute> rows;
  for (auto [state, paths] : unreportedWrites)
    rows.push_back(integerStructAttr(rowType, {state, paths}));
  makeConstantGlobal(module, location,
                     LLVM::LLVMArrayType::get(rowType, rows.size()),
                     unreportedWritesName, LLVM::Linkage::Internal, 4,
                     ArrayAttr::get(context, rows));
}

LogicalResult NativeEvalPlanBuilder::emitSchedulePlan() {
  emitUnreportedWrites();
  constexpr StringLiteral generatedRootsName =
      "__talos_aot_nba_generated_roots_v1";
  if (!generatedNBARoots.empty()) {
    auto byte = builder.getI8Type();
    makeConstantGlobal(module, location,
                       LLVM::LLVMArrayType::get(byte, generatedNBARoots.size()),
                       generatedRootsName, LLVM::Linkage::Internal, 1,
                       integerArrayAttr(byte, generatedNBARoots));
  }
  FailureOr<StringRef> runtimeCoordinator =
      clockKernels.empty() ? FailureOr<StringRef>(StringRef())
                           : makeRuntimeCoordinatorEntry(module);
  if (failed(runtimeCoordinator))
    return failure();
  auto planType = getNativeSchedulePlanLLVMType(context);
  makeConstantGlobal(
      module, location, planType, planName, LLVM::Linkage::Internal, 8,
      [&](OpBuilder &initializerBuilder) {
        Value value =
            LLVM::ZeroOp::create(initializerBuilder, location, planType);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32,
                                         getNativeSchedulePlanSize(dataLayout)),
                            NativeSchedulePlanField::Size);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i64,
                                         graphLayoutChecksum),
                            NativeSchedulePlanField::GraphLayoutChecksum);
        value =
            insertValue(initializerBuilder, location, value,
                        LLVM::AddressOfOp::create(initializerBuilder, location,
                                                  pointer, stateName),
                        NativeSchedulePlanField::MutableState);
        value = insertValue(
            initializerBuilder, location, value,
            llvmConstant(initializerBuilder, location, i64,
                         uint64_t{actorCount} * dataLayout.getPointerSize()),
            NativeSchedulePlanField::MutableStateSize);
        value = insertValue(
            initializerBuilder, location, value,
            llvmConstant(initializerBuilder, location, i32, actorCount),
            NativeSchedulePlanField::ActorCapacity);
        value = insertValue(
            initializerBuilder, location, value,
            llvmConstant(
                initializerBuilder, location, i32,
                (fullyStatic ? TALOS_RT_NATIVE_SCHEDULE_FULLY_STATIC : 0) |
                    (rootSlotZero ? TALOS_RT_NATIVE_SCHEDULE_ROOT_SLOT_ZERO
                                  : 0) |
                    (staticControlEnabled
                         ? TALOS_RT_NATIVE_SCHEDULE_STATIC_CONTROL
                         : 0) |
                    (staticFanoutEnabled
                         ? TALOS_RT_NATIVE_SCHEDULE_STATIC_FANOUT
                         : 0) |
                    (enableDirectState ? TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE
                                       : 0) |
                    (enableStaticNBA ? TALOS_RT_NATIVE_SCHEDULE_STATIC_NBA
                                     : 0) |
                    (closedEvalSchedule
                         ? TALOS_RT_NATIVE_SCHEDULE_GENERATED_ACTIONS
                         : 0) |
                    (guardedFanoutEnabled
                         ? TALOS_RT_NATIVE_SCHEDULE_GUARDED_FANOUT
                         : 0) |
                    (guardedSpecializationEnabled
                         ? TALOS_RT_NATIVE_SCHEDULE_GUARDED_SPECIALIZATION
                         : 0) |
                    (cleanSuperstepEnabled && fullyStatic
                         ? TALOS_RT_NATIVE_SCHEDULE_CLEAN_SUPERSTEP
                         : 0) |
                    (cleanSuperstepEnabled && staticEvalIsland
                         ? TALOS_RT_NATIVE_SCHEDULE_STATIC_EVAL_ISLAND
                         : 0) |
                    (cleanSuperstepEnabled && staticEvalIsland &&
                             ::talos::schedule::has<
                                 ::talos::schedule::Field::EvalRuntimeCalendar>(
                                 module)
                         ? TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL
                         : 0) |
                    (sharedPeriodic ? TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC
                                    : 0) |
                    (cleanSuperstepEnabled && staticEvalIsland
                         ? assertionPlanFlags
                         : 0) |
                    (constantDPIQueryExports && cleanSuperstepEnabled &&
                             staticEvalIsland &&
                             ::talos::schedule::has<
                                 ::talos::schedule::Field::EvalRuntimeCalendar>(
                                 module)
                         ? TALOS_RT_NATIVE_SCHEDULE_CONSTANT_QUERY_EXPORTS
                         : 0) |
                    (::talos::schedule::has<
                         ::talos::schedule::Field::EvalPostponedObservers>(
                         module)
                         ? TALOS_RT_NATIVE_SCHEDULE_POSTPONED_HOOKS
                         : 0) |
                    (needsPublishingNBACommit() &&
                             module.lookupSymbol(evalRuntimeYieldName)
                         ? TALOS_RT_NATIVE_SCHEDULE_PUBLISHING_NBA
                         : 0) |
                    (privateReadyStores
                         ? TALOS_RT_NATIVE_SCHEDULE_PRIVATE_READY_STORES
                         : 0) |
                    (staticNBAPlan.generatedBesideOrderedQueue
                         ? TALOS_RT_NATIVE_SCHEDULE_WATCHABLE_NBAS |
                               (staticNBAPlan.contextImports
                                    ? TALOS_RT_NATIVE_SCHEDULE_CONTEXT_IMPORTS
                                    : 0) |
                               (staticNBAPlan.orderSeenByConditions
                                    ? TALOS_RT_NATIVE_SCHEDULE_NBA_CONDITIONS
                                    : 0)
                         : 0) |
                    TALOS_RT_NATIVE_SCHEDULE_EVAL),
            NativeSchedulePlanField::Flags);
        value = insertValue(
            initializerBuilder, location, value,
            detail::createStatePlaneAddress(initializerBuilder, location,
                                            schedule::StatePlane::Value),
            NativeSchedulePlanField::StateValue);
        value = insertValue(
            initializerBuilder, location, value,
            detail::createStatePlaneAddress(initializerBuilder, location,
                                            schedule::StatePlane::Unknown),
            NativeSchedulePlanField::StateUnknown);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i64,
                                         stateLayout.bitCount),
                            NativeSchedulePlanField::StateBitCount);
        value =
            insertValue(initializerBuilder, location, value,
                        LLVM::AddressOfOp::create(initializerBuilder, location,
                                                  pointer, bindName),
                        NativeSchedulePlanField::Bind);
        value = insertValue(initializerBuilder, location, value,
                            LLVM::AddressOfOp::create(
                                initializerBuilder, location, pointer, runName),
                            NativeSchedulePlanField::Run);
        value =
            insertValue(initializerBuilder, location, value,
                        LLVM::AddressOfOp::create(initializerBuilder, location,
                                                  pointer, snapshotName),
                        NativeSchedulePlanField::FallbackSnapshot);
        Value rootsAddress =
            nbaRoots.empty()
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, nbaRootsName)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, rootsAddress,
                            NativeSchedulePlanField::NBARoots);
        value = insertValue(
            initializerBuilder, location, value,
            llvmConstant(initializerBuilder, location, i32, nbaRoots.size()),
            NativeSchedulePlanField::NBARootCount);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32, 0),
                            NativeSchedulePlanField::Reserved0);
        Value sitesAddress =
            nbaSites.empty()
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, nbaSitesName)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, sitesAddress,
                            NativeSchedulePlanField::NBASites);
        value = insertValue(
            initializerBuilder, location, value,
            llvmConstant(initializerBuilder, location, i64, nbaSites.size()),
            NativeSchedulePlanField::NBASiteCount);
        Value fanoutAddress =
            fanoutEntries.empty()
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, fanoutName)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, fanoutAddress,
                            NativeSchedulePlanField::FanoutEntries);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i64,
                                         fanoutEntries.size()),
                            NativeSchedulePlanField::FanoutEntryCount);
        Value actorRootsAddress =
            actorRoots.empty()
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, actorRootsName)
                      .getResult();
        value =
            insertValue(initializerBuilder, location, value, actorRootsAddress,
                        NativeSchedulePlanField::ActorRoots);
        value = insertValue(
            initializerBuilder, location, value,
            llvmConstant(initializerBuilder, location, i64, actorRoots.size()),
            NativeSchedulePlanField::ActorRootCount);
        Value commitAddress =
            enableStaticNBA
                ? LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, runtimeNBACommitName)
                      .getResult()
                : LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, commitAddress,
                            NativeSchedulePlanField::NBACommit);
        Value specializationFast =
            guardedSpecializationEnabled
                ? LLVM::AddressOfOp::create(
                      initializerBuilder, location, pointer,
                      "__talos_static_specialization_fast_v1")
                      .getResult()
                : LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult();
        value =
            insertValue(initializerBuilder, location, value, specializationFast,
                        NativeSchedulePlanField::SpecializationFast);
        Value dirtyRoots =
            nbaDirtyWordCount == 0
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, nbaDirtyRootsName)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, dirtyRoots,
                            NativeSchedulePlanField::NBADirtyRoots);
        value = insertValue(
            initializerBuilder, location, value,
            llvmConstant(initializerBuilder, location, i32, nbaDirtyWordCount),
            NativeSchedulePlanField::NBADirtyWordCount);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32, 0),
                            NativeSchedulePlanField::Reserved1);
        Value dirtySummary =
            nbaDirtySummaryWordCount == 0
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, nbaDirtySummaryName)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, dirtySummary,
                            NativeSchedulePlanField::NBADirtySummary);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32,
                                         nbaDirtySummaryWordCount),
                            NativeSchedulePlanField::NBADirtySummaryWordCount);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32, 0),
                            NativeSchedulePlanField::Reserved2);
        Value clocksAddress =
            clockKernels.empty()
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, clockKernelsName)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, clocksAddress,
                            NativeSchedulePlanField::ClockKernels);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32,
                                         clockKernels.size()),
                            NativeSchedulePlanField::ClockKernelCount);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32, 0),
                            NativeSchedulePlanField::Reserved3);
        Value mergedAddress =
            mergedFragments.empty()
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, mergedFragmentsName)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, mergedAddress,
                            NativeSchedulePlanField::MergedFragments);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i64,
                                         mergedFragments.size()),
                            NativeSchedulePlanField::MergedFragmentCount);
        Value coordinatorAddress =
            clockKernels.empty()
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, *runtimeCoordinator)
                      .getResult();
        value =
            insertValue(initializerBuilder, location, value, coordinatorAddress,
                        NativeSchedulePlanField::TimeslotCoordinator);
        Value promotionInvalidateAddress = LLVM::AddressOfOp::create(
            initializerBuilder, location, pointer, promotionInvalidateName);
        value = insertValue(initializerBuilder, location, value,
                            promotionInvalidateAddress,
                            NativeSchedulePlanField::PromotionInvalidate);
        Value promotionQueryAddress = LLVM::AddressOfOp::create(
            initializerBuilder, location, pointer, promotionQueryName);
        value = insertValue(initializerBuilder, location, value,
                            promotionQueryAddress,
                            NativeSchedulePlanField::PromotionReady);
        value =
            insertValue(initializerBuilder, location, value,
                        LLVM::AddressOfOp::create(initializerBuilder, location,
                                                  pointer, invalidateRangeName),
                        NativeSchedulePlanField::PromotionInvalidateRange);
        value =
            insertValue(initializerBuilder, location, value,
                        LLVM::AddressOfOp::create(initializerBuilder, location,
                                                  pointer, recheckRangeName),
                        NativeSchedulePlanField::PromotionRecheckRange);
        Value orderedCount =
            hasOrderedNBA &&
                    ::talos::schedule::has<
                        ::talos::schedule::Field::EvalRuntimeCalendar>(module)
                ? evalNBAQueueField(initializerBuilder, location, 1)
                : LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, orderedCount,
                            NativeSchedulePlanField::NBAOrderedCount);
        Value bridge =
            LLVM::ZeroOp::create(initializerBuilder, location, pointer);
        if (hasOrderedNBA &&
            ::talos::schedule::has<
                ::talos::schedule::Field::EvalRuntimeCalendar>(module))
          bridge =
              LLVM::AddressOfOp::create(initializerBuilder, location, pointer,
                                        "__talos_eval_nba_runtime_bridge_v1");
        value = insertValue(initializerBuilder, location, value, bridge,
                            NativeSchedulePlanField::NBAOrderedBridge);
        // Only a coordinator that checks the word at its NBA cut defines it
        // (materializeNativeEvalDispatch, which has run by now: the plan
        // names its coordinator); runtime-calendar coordinators already drain
        // runtime work there through prepare_eval_nba.
        assert(
            (clockKernels.empty() || module.lookupSymbol(evalDispatchName)) &&
            "plan built before its coordinator");
        Value yield =
            module.lookupSymbol(evalRuntimeYieldName)
                ? LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, evalRuntimeYieldName)
                      .getResult()
                : LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, yield,
                            NativeSchedulePlanField::RuntimeYield);
        Value handOver =
            needsNBAHandOver()
                ? LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, nbaHandOverName)
                      .getResult()
                : LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, handOver,
                            NativeSchedulePlanField::NBAHandOver);
        bool completeCaptures = needsNativeNBAMetadataExport(
            module, staticNBAPlan, scalarRootsByWord);
        Value complete =
            completeCaptures
                ? LLVM::AddressOfOp::create(
                      initializerBuilder, location, pointer,
                      "__talos_eval_export_nba_metadata_v1")
                      .getResult()
                : LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, complete,
                            NativeSchedulePlanField::NBACompleteCaptures);
        Value queued =
            module.lookupSymbol(nbaQueuedRootsName)
                ? LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, nbaQueuedRootsName)
                      .getResult()
                : LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, queued,
                            NativeSchedulePlanField::NBAQueuedRoots);
        auto insertTable = [&](StringRef name, uint64_t size,
                               NativeSchedulePlanField table,
                               NativeSchedulePlanField count) {
          if (size == 0)
            return;
          Value rows = LLVM::AddressOfOp::create(initializerBuilder, location,
                                                 pointer, name);
          value = insertValue(initializerBuilder, location, value, rows, table);
          Value rowCount =
              llvmConstant(initializerBuilder, location, i64, size);
          value =
              insertValue(initializerBuilder, location, value, rowCount, count);
        };
        insertTable(watchedRangesName, staticFanoutPlan.watchedRanges.size(),
                    NativeSchedulePlanField::WatchedRanges,
                    NativeSchedulePlanField::WatchedRangeCount);
        insertTable(unreportedWritesName, unreportedWrites.size(),
                    NativeSchedulePlanField::UnreportedWrites,
                    NativeSchedulePlanField::UnreportedWriteCount);
        if (!generatedNBARoots.empty()) {
          Value roots = LLVM::AddressOfOp::create(initializerBuilder, location,
                                                  pointer, generatedRootsName);
          value = insertValue(initializerBuilder, location, value, roots,
                              NativeSchedulePlanField::NBAGeneratedRoots);
        }
        return value;
      });
  declareNativeRuntimes(module,
                        {NativeRuntimeEntry::SchedulerSnapshotAot,
                         NativeRuntimeEntry::EvalNbaHandOver,
                         NativeRuntimeEntry::SchedulerRunAotNodes,
                         NativeRuntimeEntry::SchedulerPreparePeriodicAot,
                         NativeRuntimeEntry::SchedulerHandoffPeriodicAot,
                         NativeRuntimeEntry::GcDesignate,
                         NativeRuntimeEntry::SchedulerDrainPeriodicAot,
                         NativeRuntimeEntry::SchedulerEnterPeriodicAot,
                         NativeRuntimeEntry::SchedulerEnterSampledPeriodicAot,
                         NativeRuntimeEntry::SchedulerPostponedSlotAot,
                         NativeRuntimeEntry::StaticNbaCommitRoot,
                         NativeRuntimeEntry::StaticNbaCommitRoots,
                         NativeRuntimeEntry::StaticNbaCommitOrdered,
                         NativeRuntimeEntry::StaticNbaCommitWideOrdered,
                         NativeRuntimeEntry::StaticNbaDirectCommitGuard,
                         NativeRuntimeEntry::StaticNbaAccountGeneratedCommits,
                         NativeRuntimeEntry::SchedulerActivateStaticNodes,
                         NativeRuntimeEntry::SchedulerDirectFragmentEnter,
                         NativeRuntimeEntry::SchedulerDirectFragmentLeave,
                         NativeRuntimeEntry::SchedulerExecuteAotActor,
                         NativeRuntimeEntry::SchedulerPrioritySignalPending,
                         NativeRuntimeEntry::SchedulerQueueAotCheckpoint});
  if (native::has<native::CheckWakeups>(module))
    declareNativeRuntimes(
        module, {NativeRuntimeEntry::StaticNbaCommitOrderedChecked,
                 NativeRuntimeEntry::StaticNbaCommitWideOrderedChecked});
  materializeNativeNBAMetadataExport(module, staticNBAPlan, scalarRootsByWord,
                                     directOwnerHandoffBlock);
  return success();
}

FailureOr<bool> NativeEvalPlanBuilder::build() {
  if (failed(selectGeneratedEvalBodies()))
    return failure();
  FailureOr<bool> normalized = normalizeClockKernelEvalBodies();
  if (failed(normalized) || !*normalized)
    return normalized;
  adoptResolvedPlan();
  planOrderedNBARootsAndBanks();
  if (failed(verifyOrderedNBAStages()))
    return failure();
  if (failed(decideScheduleModes()))
    return failure();
  emitScheduleStateGlobals();
  if (failed(emitPromotionReadinessFunctions()))
    return failure();
  if (failed(emitNodeTablesAndIngressGlobals()))
    return failure();
  if (native::has<native::CheckWakeups>(module))
    emitSleepNotes();
  if (failed(rewriteClockKernelTransitions()))
    return failure();
  if (failed(emitRootSlotTables()))
    return failure();
  emitStaticScheduleTables();
  if (failed(emitBindAndRunFunctions()))
    return failure();
  if (failed(planCoordinatorAndEmitDispatch()))
    return failure();
  beginNBACommitFunction();
  emitOrderedNBAQueueDrain();
  if (failed(emitDynamicNBASlotCommits()))
    return failure();
  prepareScalarNBACommit();
  emitScalarNBACommitWords();
  emitGenericNBAEpilogue();
  emitStaticPublicationAndScalarLoop();
  emitRuntimeNBACommit();
  emitNBAKnownProbe();
  if (failed(emitSchedulePlan()))
    return failure();
  return true;
}

FailureOr<bool> makeNativeEvalPlan(
    ModuleOp module, const llvm::DataLayout &dataLayout, uint32_t actorCount,
    ArrayRef<talos_rt_native_schedule_node> executableNodes,
    const ResolvedNativeEvalPlan &resolvedPlan,
    const NativeStateLayout &stateLayout,
    const NativeStaticNBAPlan &staticNBAPlan,
    const NativeStaticFanoutPlan &staticFanoutPlan,
    ArrayRef<talos_rt_static_actor_root> actorRoots,
    ArrayRef<uint32_t> writableVPIUnscopedActors,
    ArrayRef<NativeDirectFragment> directFragments,
    schedule::ComputeGraphAttr computeGraph,
    ArrayRef<NativePeriodicClock> periodicClocks,
    ArrayRef<NativePeriodicAlias> periodicAliases, bool enableDirectState,
    bool enableStaticNBA, bool enableStaticControl, bool enableStaticFanout,
    bool enableCleanSuperstep, bool fullyStatic, bool staticEvalIsland,
    bool rootSlotZero, bool constantDPIQueryExports,
    const analysis::SimulationVPIAnalysis &vpi,
    std::optional<NativeEvalDecline> &decline) {
  NativeEvalPlanBuilder builder(
      module, dataLayout, actorCount, executableNodes, resolvedPlan,
      stateLayout, staticNBAPlan, staticFanoutPlan, actorRoots,
      writableVPIUnscopedActors, directFragments, computeGraph, periodicClocks,
      periodicAliases, enableDirectState, enableStaticNBA, enableStaticControl,
      enableStaticFanout, enableCleanSuperstep, fullyStatic, staticEvalIsland,
      rootSlotZero, constantDPIQueryExports, vpi);
  FailureOr<bool> made = builder.build();
  decline = std::move(builder.decline);
  return made;
}

} // namespace talos::detail
