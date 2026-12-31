//===- SimulationEvalDispatchMaterialization.cpp ----------------------===//

#include "SimulationAOTPlanning.h"
#include "SimulationEvalNBAQueue.h"
#include "SimulationEvalReadySet.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"

#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/Support/SaveAndRestore.h"

#include <map>

using namespace mlir;

namespace talos::detail {
namespace {

constexpr StringLiteral periodicTerminationName =
    "__talos_periodic_termination_v1";
constexpr StringLiteral terminationContextName =
    "__talos_eval_termination_context_v1";
constexpr StringLiteral nbaKnownName = "__talos_eval_nba_known_v1";
constexpr StringLiteral evalFourStateNBAHandoffName =
    "__talos_eval_four_state_nba_handoff_v1";
constexpr StringLiteral evalWriteRootsGuardName =
    "__talos_eval_write_guard_roots_v1";
constexpr StringLiteral evalMixedUnitsName = "__talos_eval_mixed_units_v1";
constexpr StringLiteral evalOwnerRootsName = "__talos_eval_owner_roots_v1";
constexpr StringLiteral evalOwnerUnitStartsName =
    "__talos_eval_owner_unit_starts_v1";
constexpr StringLiteral evalOwnerUnitsName = "__talos_eval_owner_units_v1";

} // namespace

void collectPollCallers(ModuleOp module,
                        llvm::StringMap<PollCallers> &callers) {
  module.walk([&](Operation *op) {
    if (auto call = dyn_cast<LLVM::CallOp>(op)) {
      if (call.getCallee())
        if (auto found = callers.find(*call.getCallee());
            found != callers.end())
          found->second.calls.push_back(call);
    } else if (auto address = dyn_cast<LLVM::AddressOfOp>(op)) {
      if (auto found = callers.find(address.getGlobalName());
          found != callers.end())
        found->second.escapes = true;
    }
  });
}

// A priority wait must preempt the next generated owner at the same poll
// point (1800-2023 4.5, 16.12). Keep the address across the sweep and reload
// the latch at every poll. A set latch still takes the runtime's live check.
// This pays off where a function polls more than once: at several sites, or
// at one inside a loop, such as the coordinator's owner loop. A function that
// the coordinator calls, such as a word executor, takes the address from it.
void lowerNativePrioritySignalPolls(ModuleOp module) {
  if (!schedule::has<schedule::Field::EvalRuntimeCalendar>(module) ||
      !schedule::has<schedule::Field::EvalAssertionObservers>(module))
    return;
  constexpr StringLiteral pending = getNativeRuntimeSymbol(
      NativeRuntimeEntry::SchedulerPrioritySignalPending);
  SmallVector<LLVM::LLVMFuncOp> functions;
  llvm::StringMap<PollCallers> callers;
  for (auto fn : module.getOps<LLVM::LLVMFuncOp>())
    if (!fn.isExternal() &&
        (fn.getSymName() == "__talos_aot_schedule_run_v1" ||
         schedule::hasEvalRoles(fn, schedule::EvalRole::Dispatch))) {
      functions.push_back(fn);
      callers.try_emplace(fn.getSymName());
    }
  collectPollCallers(module, callers);
  // The latch's address for the context argument `context` of its function.
  llvm::MapVector<BlockArgument, Value> flags;
  auto flagFor = [&](BlockArgument context) {
    Value &flag = flags[context];
    if (!flag) {
      auto address = declareNativeRuntime(
          module, NativeRuntimeEntry::SchedulerPrioritySignalFlag);
      OpBuilder b = OpBuilder::atBlockBegin(context.getOwner());
      flag = LLVM::CallOp::create(b, context.getLoc(), address,
                                  ValueRange{context})
                 .getResult();
    }
    return flag;
  };
  for (auto fn : functions) {
    llvm::MapVector<BlockArgument, SmallVector<LLVM::CallOp>> groups;
    fn.walk([&](LLVM::CallOp call) {
      if (call.getCallee() == pending && call.getArgOperands().size() == 1)
        if (auto arg = dyn_cast<BlockArgument>(call.getArgOperands().front()))
          if (arg.getOwner() == &fn.getBody().front())
            groups[arg].push_back(call);
    });
    // Whether `block` lies on a cycle of the function's CFG.
    auto repeats = [](Block *block) {
      SmallVector<Block *> pending(block->getSuccessors());
      llvm::SmallPtrSet<Block *, 16> visited;
      while (!pending.empty()) {
        Block *next = pending.pop_back_val();
        if (next == block)
          return true;
        if (visited.insert(next).second)
          llvm::append_range(pending, next->getSuccessors());
      }
      return false;
    };
    for (auto &[context, calls] : groups) {
      const PollCallers &known = callers.lookup(fn.getSymName());
      unsigned index = context.getArgNumber();
      // The coordinator itself keeps its signature: the plan calls it.
      bool handed =
          groups.size() == 1 && !known.escapes && !known.calls.empty() &&
          !fn.getArgAttrsAttr() &&
          llvm::all_of(known.calls, [&](LLVM::CallOp call) {
            auto caller = call->getParentOfType<LLVM::LLVMFuncOp>();
            auto arg = dyn_cast<BlockArgument>(call.getArgOperands()[index]);
            return caller != fn && arg && !call.getArgAttrsAttr() &&
                   schedule::hasEvalRoles(caller,
                                          schedule::EvalRole::Dispatch) &&
                   arg.getOwner() == &caller.getBody().front();
          });
      if (!handed && calls.size() < 2 && !repeats(calls.front()->getBlock()))
        continue;
      OpBuilder b(module.getContext());
      if (handed) {
        auto type = fn.getFunctionType();
        SmallVector<Type> inputs(type.getParams());
        inputs.push_back(context.getType());
        flags[context] =
            fn.getBody().front().addArgument(context.getType(), fn.getLoc());
        fn.setFunctionType(
            LLVM::LLVMFunctionType::get(type.getReturnType(), inputs));
        for (LLVM::CallOp call : known.calls)
          call.getCalleeOperandsMutable().append(
              flagFor(cast<BlockArgument>(call.getArgOperands()[index])));
      }
      Value flag = flagFor(context);
      for (auto call : calls) {
        Location loc = call.getLoc();
        Block *head = call->getBlock();
        Block *check = head->splitBlock(Block::iterator(call));
        Block *next = check->splitBlock(std::next(Block::iterator(call)));
        Value result = next->addArgument(b.getI32Type(), loc);
        call.getResult().replaceAllUsesWith(result);
        b.setInsertionPointToEnd(head);
        Value byte = LLVM::LoadOp::create(b, loc, b.getI8Type(), flag, 1);
        Value latched =
            LLVM::ICmpOp::create(b, loc, LLVM::ICmpPredicate::ne, byte,
                                 llvmConstant(b, loc, b.getI8Type(), 0));
        LLVM::CondBrOp::create(
            b, loc, latched, check, ValueRange{}, next,
            ValueRange{llvmConstant(b, loc, b.getI32Type(), 0)});
        b.setInsertionPointToEnd(check);
        LLVM::BrOp::create(b, loc, ValueRange{call.getResult()}, next);
      }
    }
  }
}

// The held set's layout: a ready-set layout depends only on its leaf count,
// and its storage size grows strictly with it.
static EvalReadySetLayout heldWakeLayout(LLVM::GlobalOp held) {
  uint64_t storage =
      cast<LLVM::LLVMArrayType>(held.getGlobalType()).getNumElements();
  for (uint64_t leaves = 1; leaves <= storage; ++leaves) {
    EvalReadySetLayout layout(static_cast<uint32_t>(leaves * 64));
    if (layout.storageWords == storage)
      return layout;
  }
  llvm_unreachable("held wake set without a ready-set layout");
}

// The merge itself, emitted once per module: callers test the held set first,
// so it runs only when an early NBA update published a wake.
static LLVM::LLVMFuncOp
getOrCreateNBAHeldWakeMerge(ModuleOp module, ArrayRef<int32_t> words,
                            const EvalReadySetLayout &layout, Location loc) {
  if (auto existing =
          module.lookupSymbol<LLVM::LLVMFuncOp>(evalNBAHeldMergeName))
    return existing;
  OpBuilder builder = OpBuilder::atBlockEnd(module.getBody());
  MLIRContext *context = module.getContext();
  auto function = LLVM::LLVMFuncOp::create(
      builder, loc, evalNBAHeldMergeName,
      LLVM::LLVMFunctionType::get(LLVM::LLVMVoidType::get(context), {}),
      LLVM::Linkage::Internal);
  Region *region = &function.getBody();
  auto newBlock = [&] {
    Block *block = new Block;
    region->push_back(block);
    return block;
  };
  builder.setInsertionPointToStart(newBlock());
  Type i64 = builder.getI64Type();
  auto constant = [&](uint64_t value) {
    return llvmConstant(builder, loc, i64, value);
  };
  using schedule::ReadySet;
  // Word `index` of `set`, or the word `dynamic` selects.
  auto load = [&](ReadySet set, Value dynamic, uint64_t index) -> Value {
    return schedule::NativeReadyWordLoadOp::create(builder, loc, set, dynamic,
                                                   index);
  };
  auto store = [&](Value value, ReadySet set, Value dynamic, uint64_t index) {
    schedule::NativeReadyWordStoreOp::create(builder, loc, value, set, dynamic,
                                             index);
  };
  // Move one word: OR it into the same ingress word, then clear it. Dirty
  // words move the same way: a held dirty bit covers a held word that the
  // merge may make nonempty in the ingress set, whose dirty bit it then sets.
  auto move = [&](Value dynamic, uint64_t index) {
    Value value = load(ReadySet::HeldWakes, dynamic, index);
    store(arith::OrIOp::create(builder, loc,
                               load(ReadySet::Ingress, dynamic, index), value),
          ReadySet::Ingress, dynamic, index);
    store(constant(0), ReadySet::HeldWakes, dynamic, index);
  };
  if (!layout.hasSummaries()) {
    for (int32_t index : words)
      move(Value{}, index);
  } else {
    // Walk the set bits of each first-level summary word that covers a listed
    // leaf: only the held leaves are touched.
    SmallVector<unsigned> groups;
    for (int32_t index : words)
      if (groups.empty() || groups.back() != unsigned(index) / 64)
        groups.push_back(unsigned(index) / 64);
    for (unsigned group : groups) {
      Value summary =
          load(ReadySet::HeldWakes, Value{}, layout.offsets[1] + group);
      Block *visit = newBlock(), *loop = newBlock(), *body = newBlock(),
            *next = newBlock();
      loop->addArgument(i64, loc);
      cf::CondBranchOp::create(
          builder, loc,
          arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::ne,
                                summary, constant(0)),
          visit, ValueRange{}, next, ValueRange{});
      builder.setInsertionPointToStart(visit);
      move(Value{}, layout.offsets[1] + group);
      cf::BranchOp::create(builder, loc, loop, ValueRange{summary});
      builder.setInsertionPointToStart(loop);
      Value bits = loop->getArgument(0);
      cf::CondBranchOp::create(
          builder, loc,
          arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::ne, bits,
                                constant(0)),
          body, ValueRange{}, next, ValueRange{});
      builder.setInsertionPointToStart(body);
      Value leaf = arith::AddIOp::create(
          builder, loc,
          LLVM::CountTrailingZerosOp::create(builder, loc, i64, bits, true),
          constant(uint64_t{group} * 64));
      move(leaf, 0);
      cf::BranchOp::create(
          builder, loc, loop,
          ValueRange{arith::AndIOp::create(
              builder, loc, bits,
              arith::SubIOp::create(builder, loc, bits, constant(1)))});
      builder.setInsertionPointToStart(next);
    }
    for (unsigned level = 2; level != layout.levels; ++level)
      for (unsigned index = 0; index != layout.counts[level]; ++index)
        move(Value{}, layout.offsets[level] + index);
  }
  LLVM::ReturnOp::create(builder, loc, ValueRange{});
  return function;
}

Value emitNBACommitCapture(OpBuilder &builder, Location loc, ModuleOp module,
                           Value runtimeContext, bool toVPI, bool last,
                           Value next) {
  LLVM::LLVMFuncOp capture = declareNativeRuntime(
      module, toVPI ? NativeRuntimeEntry::VpiCaptureNbaCommit
                    : NativeRuntimeEntry::SchedulerPublishNbaCommit);
  SmallVector<Value> arguments{runtimeContext};
  if (toVPI)
    arguments.push_back(llvmConstant(builder, loc, builder.getI32Type(), last));
  if (!next)
    next = llvmConstant(builder, loc, builder.getI32Type(), UINT32_MAX);
  arguments.push_back(next);
  return LLVM::CallOp::create(builder, loc, capture, arguments).getResult();
}

void emitNBAHeldWakeMerge(OpBuilder &builder, Location loc, ModuleOp module,
                          Block *merged, ValueRange mergedOperands, Block *none,
                          ValueRange noneOperands) {
  auto held = module.lookupSymbol<LLVM::GlobalOp>(evalNBAHeldWakesName);
  DenseI32ArrayAttr words =
      held ? ::talos::schedule::get<::talos::schedule::Field::EvalNbaHeldWords>(
                 held)
           : DenseI32ArrayAttr{};
  if (!words || words.empty()) {
    cf::BranchOp::create(builder, loc, none, noneOperands);
    return;
  }
  EvalReadySetLayout layout = heldWakeLayout(held);
  LLVM::LLVMFuncOp merge =
      getOrCreateNBAHeldWakeMerge(module, words.asArrayRef(), layout, loc);
  Type i64 = builder.getI64Type();
  auto load = [&](uint64_t index) -> Value {
    return loadReadyWord(builder, loc, schedule::ReadySet::HeldWakes, index);
  };
  // Only the merge consumes the held set, so its top dirty words covering
  // the listed leaves are nonzero exactly when one of them is; a flat layout
  // tests its listed leaves.
  Value pending;
  if (layout.hasSummaries()) {
    unsigned shift = 6 * (layout.levels - 1);
    std::optional<uint32_t> last;
    for (int32_t index : words.asArrayRef()) {
      uint32_t top = uint32_t(index) >> shift;
      if (last == top)
        continue;
      last = top;
      Value bits = load(layout.offsets[layout.levels - 1] + top);
      pending =
          pending ? arith::OrIOp::create(builder, loc, pending, bits) : bits;
    }
  } else {
    pending = llvmConstant(builder, loc, i64, 0);
    for (int32_t index : words.asArrayRef())
      pending = arith::OrIOp::create(builder, loc, pending, load(index));
  }
  Block *call = new Block;
  builder.getInsertionBlock()->getParent()->push_back(call);
  cf::CondBranchOp::create(
      builder, loc,
      arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::ne, pending,
                            llvmConstant(builder, loc, i64, 0)),
      call, ValueRange{}, none, noneOperands);
  builder.setInsertionPointToStart(call);
  LLVM::CallOp::create(builder, loc, merge, ValueRange{});
  cf::BranchOp::create(builder, loc, merged, mergedOperands);
}

void releaseNBAHeldWakesBeforeReturns(LLVM::LLVMFuncOp function) {
  auto module = function->getParentOfType<ModuleOp>();
  auto held = module.lookupSymbol<LLVM::GlobalOp>(evalNBAHeldWakesName);
  if (!held || !::talos::schedule::has<
                   ::talos::schedule::Field::EvalNbaHeldWords>(held))
    return;
  SmallVector<LLVM::ReturnOp> returns;
  function.walk([&](LLVM::ReturnOp op) { returns.push_back(op); });
  for (LLVM::ReturnOp op : returns) {
    Block *block = op->getBlock();
    Block *tail = block->splitBlock(op);
    OpBuilder builder = OpBuilder::atBlockEnd(block);
    emitNBAHeldWakeMerge(builder, op.getLoc(), module, tail, ValueRange{},
                         tail, ValueRange{});
  }
}

/// The immutable owner revocation table of a write-capable plan, bound by
/// the generated main after plan installation
/// (talos_rt_v1_scheduler_bind_owner_revocation).
static void
emitOwnerRevocationTable(ModuleOp module, OpBuilder &builder, Location location,
                         const NativeEvalCoordinatorPlan &plan,
                         ArrayRef<SmallVector<uint32_t, 2>> ownerUnits,
                         uint32_t unitCount) {
  MLIRContext *context = module.getContext();
  OpBuilder::InsertionGuard guard(builder);
  builder.setInsertionPointToEnd(module.getBody());
  Type pointer = LLVM::LLVMPointerType::get(context);
  auto i32 = builder.getI32Type();
  auto i64 = builder.getI64Type();
  auto rowType =
      LLVM::LLVMStructType::getLiteral(context, {i32, i32, i32, i32});
  SmallVector<Attribute> rows;
  for (const talos_rt_native_owner_root &row : plan.ownerRoots)
    rows.push_back(integerStructAttr(
        rowType, {row.owner, row.static_state, row.flags, row.reserved}));
  if (!rows.empty())
    makeConstantGlobal(module, location,
                       LLVM::LLVMArrayType::get(rowType, rows.size()),
                       evalOwnerRootsName, LLVM::Linkage::Internal, 4,
                       ArrayAttr::get(context, rows));
  SmallVector<uint64_t> starts{0}, units;
  for (ArrayRef<uint32_t> owner : ownerUnits) {
    llvm::append_range(units, owner);
    starts.push_back(units.size());
  }
  makeConstantGlobal(module, location,
                     LLVM::LLVMArrayType::get(i32, starts.size()),
                     evalOwnerUnitStartsName, LLVM::Linkage::Internal, 4,
                     integerArrayAttr(i32, starts));
  if (!units.empty())
    makeConstantGlobal(module, location,
                       LLVM::LLVMArrayType::get(i32, units.size()),
                       evalOwnerUnitsName, LLVM::Linkage::Internal, 4,
                       integerArrayAttr(i32, units));
  auto tableType = LLVM::LLVMStructType::getLiteral(
      context,
      {i32, i32, pointer, i64, pointer, pointer, i32, i32, pointer, pointer});
  makeConstantGlobal(
      module, location, tableType, evalOwnerRevocationName,
      LLVM::Linkage::Internal, 8, [&](OpBuilder &init) -> Value {
        auto constant = [&](Type type, uint64_t value) -> Value {
          return llvmConstant(init, location, type, value);
        };
        auto address = [&](StringRef name, bool present) -> Value {
          return present
                     ? LLVM::AddressOfOp::create(init, location, pointer, name)
                           .getResult()
                     : LLVM::ZeroOp::create(init, location, pointer)
                           .getResult();
        };
        Value fields[] = {constant(i32, plan.ownerRevocationSize),
                          constant(i32, plan.fragments.size()),
                          address(evalOwnerRootsName, !rows.empty()),
                          constant(i64, rows.size()),
                          address(evalOwnerUnitStartsName, true),
                          address(evalOwnerUnitsName, !units.empty()),
                          constant(i32, unitCount),
                          constant(i32, 0),
                          address(evalRevokedOwnersName, true),
                          address(evalMixedUnitsName, true)};
        Value table = LLVM::UndefOp::create(init, location, tableType);
        for (auto [index, field] : llvm::enumerate(fields))
          table = insertValue(init, location, table, field, index);
        return table;
      });
}

LogicalResult
materializeNativeEvalDispatch(ModuleOp module,
                              const NativeEvalCoordinatorPlan &plan) {
  StringRef functionName = evalDispatchName;
  ArrayRef<std::string> executors = plan.fourStateExecutors;
  DenseSet<uint32_t> clockedKernelOwners =
      collectClockedKernelOwners(plan.rankedNodes);
  ArrayRef<NativeEvalClockKernel> clockKernels = plan.clockKernels;
  ArrayRef<talos_rt_native_merged_fragment> mergedFragments = plan.fragments;
  ArrayRef<std::string> mergedTwoStateExecutors = plan.twoStateExecutors;
  ArrayRef<APInt> ownerSubsumptionMasks = plan.ownerSubsumptionMasks;
  uint32_t nbaTaintWordCount = plan.nbaTaintWordCount;
  bool prioritySignalHandoff = plan.prioritySignalHandoff;
  unsigned ownerCount = std::max<size_t>(64, mergedFragments.size());
  APInt allOwners = APInt::getAllOnes(ownerCount);
  const EvalReadySetLayout readyLayout(ownerCount);
  APInt allowedOwnerMask = allOwners;
  // A multi-word set runs its Active owners by word sweep (word functions
  // below); a single word keeps per-owner selection.
  const bool sweep = readyLayout.hasSummaries();
  const bool hasDeferred = plan.firstDeferredBit < mergedFragments.size();
  const uint64_t activeBits =
      hasDeferred ? plan.firstDeferredBit : mergedFragments.size();
  auto swept = [&](uint32_t bit) { return sweep && bit < activeBits; };
  // Write-capable full VPI transfers owners at ingress instead of testing
  // them here (runtime/lib/OwnerRevocation.cpp). Each dispatch unit (a word
  // function, or the coordinator's own owner switch) has a quiet form with no
  // VPI test, used while the runtime keeps the unit's mixed bit clear, and a
  // mixed form that sends each revoked owner to its source route. A read
  // plan keeps its per-owner subscriber guard.
  const bool revocable = plan.writableVPI && !plan.guardSubscriberActors;
  const uint32_t wordUnits = sweep ? (activeBits + 63) / 64 : 0;
  // The unit of every owner the coordinator's switch dispatches.
  const uint32_t switchUnit = wordUnits;
  // Set while the mixed form of a unit is emitted.
  bool emitMixed = false;
  auto guardOwners = [&] {
    return plan.writableVPI && (!revocable || emitMixed);
  };

  MLIRContext *context = module.getContext();
  OpBuilder builder(context);
  Location location = module.getLoc();
  Type pointer = LLVM::LLVMPointerType::get(context);
  Type i32 = builder.getI32Type();
  Type i64 = builder.getI64Type();
  auto ownerMayTaintNBA = [&](unsigned owner) {
    return owner < plan.nbaTaintedOwners.size() &&
           plan.nbaTaintedOwners.test(owner);
  };
  auto markOwnerNBATaint = [&](unsigned owner) {
    if (!ownerMayTaintNBA(owner) || nbaTaintWordCount == 0)
      return;
    for (uint32_t word = 0; word != nbaTaintWordCount; ++word) {
      uint64_t mask = plan.nbaTaintMasks[owner][word];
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
  };

  if (clockKernels.empty() || mergedFragments.empty() ||
      executors.size() != mergedFragments.size() ||
      ownerSubsumptionMasks.size() != mergedFragments.size())
    return success();
  // Executor symbols are fixed inputs. The coordinator emitted below is not
  // part of this lookup snapshot, and no executor is added, renamed or erased.
  SymbolTable executorSymbols(module);
  builder.setInsertionPointToEnd(module.getBody());
  struct GuardTable {
    StringAttr name;
    size_t first = 0;
    size_t cacheIndex = 0;
  };
  SmallVector<GuardTable> guardTables;
  llvm::StringMap<std::pair<GuardTable, size_t>> rankedGuards;
  constexpr StringLiteral writerEpochName = "__talos_read_guard_epoch";
  constexpr StringLiteral writerCacheName = "__talos_read_guard_cache";
  if (plan.cacheReadOwnerGuard)
    LLVM::GlobalOp::create(builder, location, i64, false,
                           LLVM::Linkage::Internal, writerEpochName,
                           builder.getI64IntegerAttr(1), 8);
  if (revocable) {
    schedule::set<schedule::Field::EvalWritableVpi>(module,
                                                    builder.getUnitAttr());
    // One bit per owner record and per dispatch unit, written only by the
    // runtime (talos_rt_native_owner_revocation).
    auto bitset = [&](StringRef name, uint64_t bits) {
      auto type = LLVM::LLVMArrayType::get(
          i64, std::max<uint64_t>(1, (bits + 63) / 64));
      auto global =
          LLVM::GlobalOp::create(builder, location, type, false,
                                 LLVM::Linkage::Internal, name, Attribute{}, 8);
      auto *init = new Block;
      global.getInitializerRegion().push_back(init);
      OpBuilder values = OpBuilder::atBlockBegin(init);
      LLVM::ReturnOp::create(values, location,
                             LLVM::ZeroOp::create(values, location, type));
    };
    bitset(evalRevokedOwnersName, mergedFragments.size());
    bitset(evalMixedUnitsName, uint64_t{switchUnit} + 1);
  }
  if (plan.guardSubscriberActors) {
    // A read plan routes an owner whose writer a client watches through its
    // fine executor, which publishes each change (IEEE 1800-2023 38.36.1).
    // One shared cold query: native partitions cannot inline thousands of
    // per-owner helpers.
    SmallVector<Type> guardTypes{pointer, pointer, i64};
    if (plan.cacheReadOwnerGuard)
      guardTypes.push_back(pointer);
    auto guard = LLVM::LLVMFuncOp::create(
        builder, location, evalWriteRootsGuardName,
        LLVM::LLVMFunctionType::get(builder.getI1Type(), guardTypes, false));
    schedule::addEvalRoles(guard, schedule::EvalRole::WriteGuard);
    schedule::set<schedule::Field::EvalWritableVpi>(module,
                                                    builder.getUnitAttr());
    Block *entry = guard.addEntryBlock(builder);
    builder.setInsertionPointToStart(entry);
    SmallVector<Value> guardArgs(entry->getArguments());
    StringRef runtimeGuard =
        getNativeRuntimeSymbol(NativeRuntimeEntry::ObservedWriterGuard);
    if (plan.cacheReadOwnerGuard) {
      guardArgs.push_back(LLVM::AddressOfOp::create(builder, location, pointer,
                                                    writerEpochName));
      runtimeGuard =
          getNativeRuntimeSymbol(NativeRuntimeEntry::ObservedWriterGuardCached);
    }
    Value checked = LLVM::CallOp::create(builder, location, TypeRange{i32},
                                         runtimeGuard, guardArgs)
                        .getResult();
    Value allowed =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                              checked, llvmConstant(builder, location, i32, 0));
    LLVM::ReturnOp::create(builder, location, allowed);
    builder.setInsertionPointAfter(guard);
    auto emitTable = [&](ArrayRef<uint32_t> states, StringRef name) {
      auto array = LLVM::LLVMArrayType::get(i32, states.size());
      auto values = DenseElementsAttr::get(
          RankedTensorType::get({static_cast<int64_t>(states.size())}, i32),
          states);
      makeConstantGlobal(module, location, array, name, LLVM::Linkage::Internal,
                         4, values);
      return builder.getStringAttr(name);
    };
    // Read guards are immutable slices of actor IDs. Keeping all slices in
    // one constant avoids an ELF symbol and LLVM global per source writer.
    SmallVector<uint32_t> readActors;
    size_t cachedSets = 0;
    auto bankName = builder.getStringAttr("__talos_eval_read_actor_guards_v1");
    auto makeGuardTable = [&](ArrayRef<uint32_t> states) -> GuardTable {
      size_t first = readActors.size();
      llvm::append_range(readActors, states);
      return {bankName, first, cachedSets++};
    };
    guardTables.resize(plan.ownerGuardInputs.size());
    llvm::DenseMap<ArrayRef<uint32_t>, GuardTable> uniqueTables;
    for (auto [owner, states] : llvm::enumerate(plan.ownerGuardInputs)) {
      if (states.empty())
        continue;
      auto [entry, inserted] = uniqueTables.try_emplace(states);
      if (inserted)
        entry->second = makeGuardTable(states);
      guardTables[owner] = entry->second;
    }
    if (sweep) {
      llvm::MapVector<StringAttr, SmallVector<uint32_t>> members;
      for (auto [owner, name] : llvm::enumerate(plan.rankedGroupExecutors))
        if (!name.empty())
          llvm::append_range(members[builder.getStringAttr(name)],
                             plan.ownerGuardInputs[owner]);
      for (auto &[name, states] : members) {
        llvm::sort(states);
        states.erase(std::unique(states.begin(), states.end()), states.end());
        auto &guard = rankedGuards[name.getValue()];
        if (!states.empty()) {
          auto same = uniqueTables.find(states);
          guard = {same != uniqueTables.end() ? same->second
                                              : makeGuardTable(states),
                   states.size()};
        }
      }
    }
    if (!readActors.empty())
      emitTable(readActors, bankName.getValue());
    if (plan.cacheReadOwnerGuard && cachedSets) {
      auto type = LLVM::LLVMArrayType::get(i64, cachedSets);
      auto global = LLVM::GlobalOp::create(builder, location, type, false,
                                           LLVM::Linkage::Internal,
                                           writerCacheName, Attribute{}, 8);
      auto *init = new Block;
      global.getInitializerRegion().push_back(init);
      OpBuilder values = OpBuilder::atBlockBegin(init);
      LLVM::ReturnOp::create(values, location,
                             LLVM::ZeroOp::create(values, location, type));
    }
  }
  bool quietEdges = module.lookupSymbol(periodicQuietName);
  SmallVector<Type> coordinatorArguments{pointer, pointer};
  if (quietEdges)
    coordinatorArguments.push_back(builder.getI1Type());
  auto fastCoordinator = LLVM::LLVMFuncOp::create(
      builder, location, functionName,
      LLVM::LLVMFunctionType::get(i32, coordinatorArguments, false));
  ::talos::schedule::set<schedule::metadata::evalCallClosureRoot>(
      fastCoordinator, builder.getUnitAttr());
  schedule::addEvalRoles(fastCoordinator, schedule::EvalRole::Dispatch);
  Block *fastEntry = fastCoordinator.addEntryBlock(builder);
  Block *dispatch = new Block;
  Block *commit = new Block;
  Block *performCommit = new Block;
  Block *afterCommit = new Block;
  Block *complete = new Block;
  complete->addArgument(i32, location);
  Block *stopped = new Block;
  Block *failed = new Block;
  failed->addArgument(i32, location);
  fastCoordinator.getBody().push_back(dispatch);
  fastCoordinator.getBody().push_back(commit);
  fastCoordinator.getBody().push_back(performCommit);
  fastCoordinator.getBody().push_back(afterCommit);
  fastCoordinator.getBody().push_back(complete);
  fastCoordinator.getBody().push_back(stopped);
  fastCoordinator.getBody().push_back(failed);
  builder.setInsertionPointToStart(fastEntry);
  Value changed = entryAlloca(builder, location, i32, 1, 4);
  Value fourStateFallback =
      entryAlloca(builder, location, builder.getI1Type(), 1, 1);
  Value stepFallbackFlag = LLVM::LoadOp::create(
      builder, location, builder.getI8Type(),
      LLVM::AddressOfOp::create(builder, location, pointer,
                                evalStepFourStateFallbackName),
      1);
  LLVM::StoreOp::create(
      builder, location,
      arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, stepFallbackFlag,
          llvmConstant(builder, location, builder.getI8Type(), 0))
          .getResult(),
      fourStateFallback, 1);
  // IEEE 1800-2023 20.2, 20.10: an owner may request the end of the
  // simulation inline, and the dispatcher then polls the context's
  // termination word after it, so no further owner runs in the time slot. The
  // periodic loop publishes the word's address when it starts; a coordinator
  // the runtime calls publishes it here, again whenever the context changes.
  bool ownersMayTerminate = false;
  // The address of that word if the coordinator published it: it belongs to
  // the context and stays the same during the call, so the coordinator's own
  // polls need not load it again.
  Value terminationWord;
  for (auto [recordIndex, record] : llvm::enumerate(mergedFragments))
    for (StringRef name :
         {StringRef(executors[recordIndex]),
          StringRef(mergedTwoStateExecutors[recordIndex])})
      if (auto executor = executorSymbols.lookup<LLVM::LLVMFuncOp>(name))
        ownersMayTerminate |=
            ::talos::schedule::has<schedule::metadata::evalMayTerminate>(
                executor);
  if (ownersMayTerminate) {
    // makeNativeEvalPlan defines both globals with the periodic loop.
    Value runtimeContext = fastEntry->getArgument(1);
    Value contextSlot = LLVM::AddressOfOp::create(builder, location, pointer,
                                                  terminationContextName);
    Value published = LLVM::ICmpOp::create(
        builder, location, LLVM::ICmpPredicate::eq,
        LLVM::LoadOp::create(builder, location, pointer, contextSlot, 8),
        runtimeContext);
    Block *publish = new Block, *entered = new Block;
    fastCoordinator.getBody().push_back(publish);
    fastCoordinator.getBody().push_back(entered);
    cf::CondBranchOp::create(builder, location, published, entered,
                             ValueRange{}, publish, ValueRange{});
    builder.setInsertionPointToStart(publish);
    declareNativeRuntime(module, NativeRuntimeEntry::SchedulerTerminationWord);
    Value word =
        LLVM::CallOp::create(builder, location, TypeRange{pointer},
                             getNativeRuntimeSymbol(
                                 NativeRuntimeEntry::SchedulerTerminationWord),
                             ValueRange{runtimeContext})
            .getResult();
    LLVM::StoreOp::create(builder, location, word,
                          LLVM::AddressOfOp::create(builder, location, pointer,
                                                    periodicTerminationName),
                          8);
    LLVM::StoreOp::create(builder, location, runtimeContext, contextSlot, 8);
    cf::BranchOp::create(builder, location, entered);
    builder.setInsertionPointToStart(entered);
    terminationWord = LLVM::LoadOp::create(
        builder, location, pointer,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  periodicTerminationName),
        8);
  }
  // IEEE 1800-2023 4.4.2.3-4.4.2.4, 4.5: deferred owners wait for
  // ordinary Active work and NBA events wait until Active and Inactive
  // are, runtime processes included; the runtime's own NBA events join the
  // same batch, so a commit also waits for them (talos_rt_native_schedule_plan
  // .runtime_yield). At such a cut a runtime scheduler call (yield word
  // ALLOWED) asks whether runtime work below `cutRegion` remains and, if so,
  // returns with its ready bits and NBA staging intact, storing
  // `yieldedWord`; the runtime calls again once that work is done. FIRST_CUT
  // passes one cut without asking. Generated drivers leave the word at
  // COMMIT and pay one load and branch here. The plan's runtime_yield field
  // points at this word (makeNativeEvalPlan). At an NBA cut with a
  // `publish` block, the answer TALOS_RT_RUNTIME_WORK_PUBLISH selects it
  // instead of `proceed`; only that answer pays the extra test.
  auto emitRuntimeCut = [&](uint32_t cutRegion, uint32_t yieldedWord,
                            Block *proceed, ValueRange proceedOperands,
                            Block *publish = nullptr) {
    constexpr unsigned wordAlignment = alignof(uint32_t);
    if (!module.lookupSymbol(evalRuntimeYieldName)) {
      OpBuilder::InsertionGuard guard(builder);
      builder.setInsertionPointToStart(module.getBody());
      LLVM::GlobalOp::create(
          builder, location, i32, /*isConstant=*/false, LLVM::Linkage::Internal,
          evalRuntimeYieldName,
          builder.getI32IntegerAttr(TALOS_RT_RUNTIME_YIELD_COMMIT),
          wordAlignment);
    }
    LLVM::LLVMFuncOp runtimeWorkPending = declareNativeRuntime(
        module, NativeRuntimeEntry::SchedulerRuntimeWorkPending);
    Value runtimeContext = fastEntry->getArgument(1);
    Value yieldWord = LLVM::AddressOfOp::create(builder, location, pointer,
                                                evalRuntimeYieldName);
    Value word =
        LLVM::LoadOp::create(builder, location, i32, yieldWord, wordAlignment);
    auto wordIs = [&](uint32_t value) -> Value {
      return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                   word,
                                   llvmConstant(builder, location, i32, value));
    };
    Block *runtimeDriven = new Block, *firstCut = new Block,
          *askRuntime = new Block, *yield = new Block;
    for (Block *block : {runtimeDriven, firstCut, askRuntime, yield})
      fastCoordinator.getBody().push_back(block);
    cf::CondBranchOp::create(builder, location,
                             wordIs(TALOS_RT_RUNTIME_YIELD_COMMIT), proceed,
                             proceedOperands, runtimeDriven, ValueRange{});
    builder.setInsertionPointToStart(runtimeDriven);
    cf::CondBranchOp::create(builder, location,
                             wordIs(TALOS_RT_RUNTIME_YIELD_FIRST_CUT), firstCut,
                             ValueRange{}, askRuntime, ValueRange{});
    builder.setInsertionPointToStart(firstCut);
    LLVM::StoreOp::create(
        builder, location,
        llvmConstant(builder, location, i32, TALOS_RT_RUNTIME_YIELD_ALLOWED),
        yieldWord, wordAlignment);
    cf::BranchOp::create(builder, location, proceed, proceedOperands);
    builder.setInsertionPointToStart(askRuntime);
    Value pending =
        LLVM::CallOp::create(
            builder, location, runtimeWorkPending,
            ValueRange{runtimeContext,
                       llvmConstant(builder, location, i32, cutRegion)})
            .getResult();
    Block *nonzero = yield;
    if (publish) {
      nonzero = new Block;
      fastCoordinator.getBody().push_back(nonzero);
    }
    cf::CondBranchOp::create(
        builder, location,
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                              pending, llvmConstant(builder, location, i32, 0)),
        nonzero, ValueRange{}, proceed, proceedOperands);
    if (publish) {
      builder.setInsertionPointToStart(nonzero);
      cf::CondBranchOp::create(
          builder, location,
          arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::eq, pending,
              llvmConstant(builder, location, i32,
                           TALOS_RT_RUNTIME_WORK_PUBLISH)),
          publish, ValueRange{}, yield, ValueRange{});
    }
    builder.setInsertionPointToStart(yield);
    // The call that commits starts from the step's four-state evidence:
    // keep what this call's owners staged (it selects the commit path).
    Value stepFallback = LLVM::AddressOfOp::create(
        builder, location, pointer, evalStepFourStateFallbackName);
    Value stepped = LLVM::LoadOp::create(builder, location, builder.getI8Type(),
                                         stepFallback, 1);
    LLVM::StoreOp::create(
        builder, location,
        arith::OrIOp::create(
            builder, location, stepped,
            arith::ExtUIOp::create(builder, location, builder.getI8Type(),
                                   LLVM::LoadOp::create(builder, location,
                                                        builder.getI1Type(),
                                                        fourStateFallback, 1))),
        stepFallback, 1);
    LLVM::StoreOp::create(builder, location,
                          llvmConstant(builder, location, i32, yieldedWord),
                          yieldWord, wordAlignment);
    cf::BranchOp::create(
        builder, location, complete,
        ValueRange{llvmConstant(builder, location, i32, TALOS_RT_OK)});
  };
  constexpr schedule::ReadySet ingressSet = schedule::ReadySet::Ingress;
  auto combinedIngress = [&] {
    return maskedReadyWords(builder, location, ingressSet, allOwners);
  };
  auto guardClean = [&](GuardTable table, size_t count,
                        Value context) -> Value {
    Value clean = llvmConstant(builder, location, builder.getI1Type(), 1);
    if (table.name) {
      // Recheck at every owner: an intervening runtime/foreign callback can
      // deposit or force a value and invalidate the fast flag mid-dispatch.
      Region *body = builder.getInsertionBlock()->getParent();
      Block *check = new Block, *join = new Block;
      join->addArgument(builder.getI1Type(), location);
      body->push_back(check);
      body->push_back(join);
      Value fast = LLVM::LoadOp::create(
          builder, location, i32,
          LLVM::AddressOfOp::create(builder, location, pointer,
                                    "__talos_static_specialization_fast_v1"),
          4);
      Value isClean =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                fast, llvmConstant(builder, location, i32, 0));
      Value cacheEntry;
      if (plan.cacheReadOwnerGuard) {
        // A stamp certifies this exact sorted actor set. Writers registered
        // between activations revoke the epoch before more work executes.
        Block *checkStamp = new Block;
        body->push_back(checkStamp);
        cf::CondBranchOp::create(builder, location, isClean, join,
                                 ValueRange{clean}, checkStamp, ValueRange{});
        builder.setInsertionPointToStart(checkStamp);
        Value bank = LLVM::AddressOfOp::create(builder, location, pointer,
                                               writerCacheName);
        cacheEntry = byteGEP(builder, location, bank,
                             table.cacheIndex * sizeof(uint64_t));
        Value cached =
            LLVM::LoadOp::create(builder, location, i64, cacheEntry, 8);
        Value epoch = LLVM::LoadOp::create(
            builder, location, i64,
            LLVM::AddressOfOp::create(builder, location, pointer,
                                      writerEpochName),
            8);
        Value hit = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, cached, epoch);
        isClean = hit;
      }
      cf::CondBranchOp::create(builder, location, isClean, join,
                               ValueRange{clean}, check, ValueRange{});
      builder.setInsertionPointToStart(check);
      Value address = LLVM::AddressOfOp::create(builder, location, pointer,
                                                table.name.getValue());
      if (table.first)
        address = byteGEP(builder, location, address,
                          uint64_t{table.first} * sizeof(uint32_t));
      SmallVector<Value> guardArgs{context, address,
                                   llvmConstant(builder, location, i64, count)};
      if (cacheEntry)
        guardArgs.push_back(cacheEntry);
      Value allowed = LLVM::CallOp::create(builder, location,
                                           TypeRange{builder.getI1Type()},
                                           evalWriteRootsGuardName, guardArgs)
                          .getResult();
      cf::BranchOp::create(builder, location, join, ValueRange{allowed});
      builder.setInsertionPointToStart(join);
      clean = join->getArgument(0);
    }
    return clean;
  };
  // Whether the runtime has revoked `owner`: one load of its bitset word.
  // A revoked owner's unit is mixed, so only mixed forms ask.
  auto ownerRevoked = [&](unsigned owner) -> Value {
    Value word = LLVM::LoadOp::create(
        builder, location, i64,
        byteGEP(builder, location,
                LLVM::AddressOfOp::create(builder, location, pointer,
                                          evalRevokedOwnersName),
                uint64_t{owner / 64} * sizeof(uint64_t)),
        8);
    Value bit = arith::AndIOp::create(
        builder, location, word,
        llvmConstant(builder, location, i64, uint64_t{1} << (owner % 64)));
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                 bit, llvmConstant(builder, location, i64, 0));
  };
  auto ownerWritableClean = [&](unsigned owner, Value context) -> Value {
    if (revocable) {
      Value revoked = ownerRevoked(owner);
      return arith::XOrIOp::create(
          builder, location, revoked,
          llvmConstant(builder, location, builder.getI1Type(), 1));
    }
    return guardClean(guardTables[owner], plan.ownerGuardInputs[owner].size(),
                      context);
  };
  // Whether dispatch unit `unit` currently runs its mixed form.
  auto unitMixed = [&](uint32_t unit) -> Value {
    Value word = LLVM::LoadOp::create(
        builder, location, i64,
        byteGEP(builder, location,
                LLVM::AddressOfOp::create(builder, location, pointer,
                                          evalMixedUnitsName),
                uint64_t{unit / 64} * sizeof(uint64_t)),
        8);
    Value bit = arith::AndIOp::create(
        builder, location, word,
        llvmConstant(builder, location, i64, uint64_t{1} << (unit % 64)));
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                 bit, llvmConstant(builder, location, i64, 0));
  };
  auto clearIngressMask = [&](const APInt &mask, Value condition = Value{}) {
    updateReadyMask(builder, location, schedule::ReadySet::Ingress, readyLayout,
                    mask, /*clear=*/true, condition);
  };
  // Every loop of the coordinator passes `dispatch`, and time does not advance
  // while it runs: owners that keep waking each other would hold it here
  // forever (IEEE 1800-2023 4.5). After some rounds, more for a design with
  // many owners, the runtime is asked: it counts them against --converge-limit,
  // takes the time step over if it can settle it, and says when it wants to be
  // asked again.
  //
  // always_comb blocks can exchange default values that way. A function of its
  // own first settles the cycles that are known here. A global counts how often
  // it was called in the time step: about as often as the runtime is asked
  // before it counts.
  constexpr int64_t firstRounds = 1024, mostSettleCalls = 1200;
  constexpr StringLiteral settleName = "__talos_eval_settle_exchanges_v1";
  const bool settles = !plan.exchangeCycles.empty();
  Value rounds = entryAlloca(builder, location, i64, 1, 8);
  LLVM::StoreOp::create(
      builder, location,
      llvmConstant(builder, location, i64,
                   settles ? firstRounds
                           : std::max<int64_t>(firstRounds, 8 * ownerCount)),
      rounds, 8);
  cf::BranchOp::create(builder, location, dispatch);
  builder.setInsertionPointToStart(dispatch);
  {
    declareNativeRuntime(module,
                         NativeRuntimeEntry::SchedulerCountGeneratedRuns);
    Block *count = new Block, *next = new Block;
    count->insertAfter(dispatch);
    next->insertAfter(count);
    Value left = LLVM::LoadOp::create(builder, location, i64, rounds, 8);
    Value one = llvmConstant(builder, location, i64, 1);
    left = arith::SubIOp::create(builder, location, left, one);
    LLVM::StoreOp::create(builder, location, left, rounds, 8);
    Value zero = llvmConstant(builder, location, i64, 0);
    Value due = arith::CmpIOp::create(builder, location,
                                      arith::CmpIPredicate::eq, left, zero);
    cf::CondBranchOp::create(builder, location, due, count, ValueRange{}, next,
                             ValueRange{});
    builder.setInsertionPointToStart(count);
    if (settles) {
      Block *settle = new Block, *limit = new Block;
      settle->insertAfter(count);
      limit->insertAfter(settle);
      declareNativeRuntime(module, NativeRuntimeEntry::SchedulerTime);
      auto global = [&](StringRef name) -> Value {
        {
          OpBuilder::InsertionGuard guard(builder);
          builder.setInsertionPointToStart(module.getBody());
          LLVM::GlobalOp::create(builder, location, i64, false,
                                 LLVM::Linkage::Internal, name,
                                 builder.getI64IntegerAttr(-1), 8);
        }
        return LLVM::AddressOfOp::create(builder, location, pointer, name);
      };
      Value lastTime = global("__talos_eval_exchange_time_v1");
      Value callsLeft = global("__talos_eval_exchange_calls_v1");
      Value now =
          LLVM::CallOp::create(builder, location, TypeRange{i64},
                               getNativeRuntimeCallee(
                                   context, NativeRuntimeEntry::SchedulerTime),
                               ValueRange{fastEntry->getArgument(1)})
              .getResult();
      Value time = LLVM::LoadOp::create(builder, location, i64, lastTime, 8);
      LLVM::StoreOp::create(builder, location, now, lastTime, 8);
      Value sameTime = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, now, time);
      Value calls = LLVM::LoadOp::create(builder, location, i64, callsLeft, 8);
      Value all = llvmConstant(builder, location, i64, mostSettleCalls);
      calls = arith::SelectOp::create(builder, location, sameTime, calls, all);
      Value ended = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, calls, zero);
      cf::CondBranchOp::create(builder, location, ended, limit, ValueRange{},
                               settle, ValueRange{});
      builder.setInsertionPointToStart(settle);
      calls = arith::SubIOp::create(builder, location, calls, one);
      LLVM::StoreOp::create(builder, location, calls, callsLeft, 8);
      // The status, and in bit 32 whether an owner ran its four-state body.
      Value result =
          LLVM::CallOp::create(builder, location, TypeRange{i64},
                               SymbolRefAttr::get(context, settleName),
                               ValueRange{fastEntry->getArgument(1)})
              .getResult();
      Value status = LLVM::TruncOp::create(builder, location, i32, result);
      Value high = arith::ShRUIOp::create(
          builder, location, result, llvmConstant(builder, location, i64, 32));
      Value fourState =
          LLVM::TruncOp::create(builder, location, builder.getI1Type(), high);
      Value before = LLVM::LoadOp::create(
          builder, location, builder.getI1Type(), fourStateFallback, 1);
      LLVM::StoreOp::create(
          builder, location,
          arith::OrIOp::create(builder, location, before, fourState),
          fourStateFallback, 1);
      Block *notOK = new Block;
      notOK->insertAfter(settle);
      Value ok = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, status,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      cf::CondBranchOp::create(builder, location, ok, limit, ValueRange{},
                               notOK, ValueRange{});
      builder.setInsertionPointToStart(notOK);
      Value stop = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, status,
          llvmConstant(builder, location, i32, TALOS_RT_TIER_UNAVAILABLE));
      cf::CondBranchOp::create(builder, location, stop, stopped, ValueRange{},
                               failed, ValueRange{status});
      builder.setInsertionPointToStart(limit);
    }
    Value counted =
        LLVM::CallOp::create(
            builder, location, TypeRange{i64},
            getNativeRuntimeCallee(
                context, NativeRuntimeEntry::SchedulerCountGeneratedRuns),
            ValueRange{fastEntry->getArgument(1)})
            .getResult();
    LLVM::StoreOp::create(builder, location, counted, rounds, 8);
    Value negated = arith::SubIOp::create(builder, location, zero, counted);
    Value status = LLVM::TruncOp::create(builder, location, i32, negated);
    Value ok = arith::CmpIOp::create(builder, location,
                                     arith::CmpIPredicate::sgt, counted, zero);
    cf::CondBranchOp::create(builder, location, ok, next, ValueRange{}, failed,
                             ValueRange{status});
    builder.setInsertionPointToStart(next);
  }
  // Continue at `running`, or at `stopping` if the word at `address` asks to
  // end the simulation. `known`: a coordinator's own published address.
  // Otherwise load it; it is null if no one published it. `poll` is an empty
  // block that is in the function already.
  auto pollTermination = [&](Value known, Block *poll, Block *running,
                             Block *stopping) {
    Value address = known;
    if (!address) {
      address = LLVM::LoadOp::create(
          builder, location, pointer,
          LLVM::AddressOfOp::create(builder, location, pointer,
                                    periodicTerminationName),
          8);
      Value absent = LLVM::ICmpOp::create(
          builder, location, LLVM::ICmpPredicate::eq, address,
          LLVM::ZeroOp::create(builder, location, pointer));
      cf::CondBranchOp::create(builder, location, absent, running, ValueRange{},
                               poll, ValueRange{});
    } else {
      cf::BranchOp::create(builder, location, poll);
    }
    builder.setInsertionPointToStart(poll);
    Value word = LLVM::LoadOp::create(builder, location, i32, address, 4);
    Value none = llvmConstant(builder, location, i32, 0);
    Value requested = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, word, none);
    cf::CondBranchOp::create(builder, location, requested, stopping,
                             ValueRange{}, running, ValueRange{});
  };
  if (plan.hasOrderedNBA) {
    Value status = LLVM::LoadOp::create(
        builder, location, i32, evalNBAQueueField(builder, location, 3), 4);
    Value ok = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, status,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    Block *proceed = new Block;
    fastCoordinator.getBody().push_back(proceed);
    cf::CondBranchOp::create(builder, location, ok, proceed, ValueRange{},
                             failed, ValueRange{status});
    builder.setInsertionPointToStart(proceed);
  }
  Block *scanReady = new Block;
  fastCoordinator.getBody().push_back(scanReady);
  if (prioritySignalHandoff) {
    Value prioritySignalPending =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(
                context, NativeRuntimeEntry::SchedulerPrioritySignalPending),
            ValueRange{fastEntry->getArgument(1)})
            .getResult();
    Value mustHandoff = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, prioritySignalPending,
        llvmConstant(builder, location, i32, 0));
    cf::CondBranchOp::create(builder, location, mustHandoff, failed,
                             ValueRange{llvmConstant(builder, location, i32,
                                                     TALOS_RT_AOT_CHECKPOINT)},
                             scanReady, ValueRange{});
  } else {
    cf::BranchOp::create(builder, location, scanReady);
  }

  builder.setInsertionPointToStart(scanReady);
  // Owners at or above firstDeferredBit wait for ordinary Active work on
  // both calendars. The NBA cut returns for a deferred clocked kernel before
  // promoting Inactive work (IEEE 1800-2023 4.4.2.3, 4.5).
  bool runtimeCalendar =
      ::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module);
  auto sourceActorEntry = NativeRuntimeEntry::SchedulerExecuteAotActor;
  if (plan.guardSubscriberActors && !runtimeCalendar &&
      schedule::has<schedule::Field::EvalPostponedObservers>(module)) {
    sourceActorEntry = NativeRuntimeEntry::SchedulerExecuteReadGuardedActor;
    declareNativeRuntime(module, sourceActorEntry);
  }
  APInt deferredOwnerMask(ownerCount, 0);
  if (hasDeferred)
    deferredOwnerMask.setBits(plan.firstDeferredBit, mergedFragments.size());
  // A finish request ends the simulation before any remaining scheduled
  // event, deferred owners included (IEEE 1800-2023 9.2.3, 20.2). A
  // runtime-calendar coordinator learns it from its NBA cut
  // (TALOS_RT_EVAL_NBA_TERMINATED); the others read the termination word,
  // which stays set when an actor that the runtime ran has already entered the
  // final phase.
  auto terminationRequested = [&]() -> Value {
    declareNativeRuntime(module, NativeRuntimeEntry::SchedulerTerminationWord);
    Value word =
        LLVM::CallOp::create(builder, location, TypeRange{pointer},
                             getNativeRuntimeSymbol(
                                 NativeRuntimeEntry::SchedulerTerminationWord),
                             ValueRange{fastEntry->getArgument(1)})
            .getResult();
    Value latch = LLVM::LoadOp::create(builder, location, i32, word, 4);
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                 latch,
                                 llvmConstant(builder, location, i32, 0));
  };
  // Every owner without its own word sweep executes from this switch.
  Block *switchBlock = new Block;
  Value bit = switchBlock->addArgument(i64, location);
  fastCoordinator.getBody().push_back(switchBlock);
  // Enter the deferred owner `selected` after ordinary Active work.
  auto enterDeferred = [&](Value selected) {
    if (runtimeCalendar) {
      cf::BranchOp::create(builder, location, commit);
      return;
    }
    Block *inactiveCut = new Block;
    fastCoordinator.getBody().push_back(inactiveCut);
    cf::CondBranchOp::create(builder, location, terminationRequested(), stopped,
                             ValueRange{}, inactiveCut, ValueRange{});
    builder.setInsertionPointToStart(inactiveCut);
    emitRuntimeCut(TALOS_RT_REGION_INACTIVE, TALOS_RT_RUNTIME_YIELD_DEFERRED,
                   switchBlock, ValueRange{selected});
  };
  // DirtyReadySetLayout indexes the whole set, including deferred owners.
  // Only a completely empty child permits clearing its parent's bit.
  auto constant = [&](uint64_t value) {
    return llvmConstant(builder, location, i64, value);
  };
  // The ingress word `index` + `offset` selects.
  auto ingressWord = [&](Value index, uint64_t offset) -> Value {
    if (offset)
      index = arith::AddIOp::create(builder, location, index, constant(offset));
    return index;
  };
  auto newCoordinatorBlock = [&] {
    Block *block = new Block;
    fastCoordinator.getBody().push_back(block);
    return block;
  };
  // Test the ordinary prefix. A summary bit can stand
  // for a whole subtree of ordinary owners. For a subtree shared with
  // deferred owners, use the prefix of the child word itself at each
  // level, down to the shared leaf (IEEE 1800-2023 4.5).
  auto activeDirty = [&]() -> Value {
    unsigned top = readyLayout.levels - 1;
    Value any = constant(0);
    uint64_t children = activeBits;
    auto include = [&](unsigned level, uint64_t word, unsigned count) {
      Value bits = loadReadyWord(builder, location, ingressSet,
                                 readyLayout.offsets[level] + word);
      if (count < 64)
        bits = arith::AndIOp::create(builder, location, bits,
                                     constant((uint64_t{1} << count) - 1));
      any = arith::OrIOp::create(builder, location, any, bits);
    };
    for (unsigned level = 0; level < top; ++level) {
      if (hasDeferred && children % 64)
        include(level, children / 64, children % 64);
      children = hasDeferred ? children / 64 : readyLayout.counts[level];
    }
    for (uint64_t word = 0; word * 64 < children; ++word)
      include(top, word, std::min<uint64_t>(64, children - word * 64));
    return any;
  };
  // Ordinary Active work is done. The lowest deferred owner runs next,
  // or the closure is quiescent. A runtime calendar's NBA cut drains the
  // deferred owners itself.
  auto emitActiveEmpty = [&] {
    if (hasDeferred && !runtimeCalendar) {
      for (unsigned word = plan.firstDeferredBit / 64;
           word * 64 < mergedFragments.size(); ++word) {
        Value pending = arith::AndIOp::create(
            builder, location,
            loadReadyWord(builder, location, ingressSet, word),
            constant(ownerMaskWord(deferredOwnerMask, word)));
        Block *execute = newCoordinatorBlock(), *next = newCoordinatorBlock();
        cf::CondBranchOp::create(builder, location,
                                 arith::CmpIOp::create(builder, location,
                                                       arith::CmpIPredicate::ne,
                                                       pending, constant(0)),
                                 execute, ValueRange{}, next, ValueRange{});
        builder.setInsertionPointToStart(execute);
        enterDeferred(
            arith::AddIOp::create(builder, location,
                                  LLVM::CountTrailingZerosOp::create(
                                      builder, location, i64, pending, true),
                                  constant(uint64_t{word} * 64)));
        builder.setInsertionPointToStart(next);
      }
    }
    cf::BranchOp::create(builder, location, commit);
  };
  Block *wordSwitch = nullptr, *afterWord = nullptr;
  if (!sweep) {
    SmallVector<Value> ready;
    for (unsigned word = 0; word != allOwners.getNumWords(); ++word)
      ready.push_back(loadReadyWord(builder, location, ingressSet, word));
    llvm::BitVector changedWords(ready.size());
    for (auto [recordIndex, record] : llvm::enumerate(mergedFragments)) {
      const APInt &subsumed = ownerSubsumptionMasks[recordIndex];
      if (subsumed.isZero() || !allowedOwnerMask[record.bit])
        continue;
      Value coordinatorPending = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne,
          arith::AndIOp::create(builder, location, ready[record.bit / 64],
                                llvmConstant(builder, location, i64,
                                             uint64_t{1} << (record.bit % 64))),
          llvmConstant(builder, location, i64, 0));
      if (plan.writableVPI)
        coordinatorPending = arith::AndIOp::create(
            builder, location, coordinatorPending,
            ownerWritableClean(recordIndex, fastEntry->getArgument(1)));
      for (unsigned word = 0; word != ready.size(); ++word) {
        uint64_t members = ownerMaskWord(subsumed, word);
        if (!members)
          continue;
        changedWords.set(word);
        Value withoutMembers = arith::AndIOp::create(
            builder, location, ready[word],
            llvmConstant(builder, location, i64, ~members));
        ready[word] = arith::SelectOp::create(
            builder, location, coordinatorPending, withoutMembers, ready[word]);
      }
    }
    for (int word : changedWords.set_bits())
      storeReadyWord(builder, location, ready[word], ingressSet, word);
    Value selectedReady = ready.front();
    Value empty = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, selectedReady,
        llvmConstant(builder, location, i64, 0));
    Block *select = new Block;
    fastCoordinator.getBody().push_back(select);
    cf::CondBranchOp::create(builder, location, empty, commit, ValueRange{},
                             select, ValueRange{});
    builder.setInsertionPointToStart(select);
    Value selectedBit = LLVM::CountTrailingZerosOp::create(
        builder, location, i64, selectedReady, true);
    if (hasDeferred) {
      Value isDeferred = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::uge, selectedBit,
          llvmConstant(builder, location, i64, plan.firstDeferredBit));
      Block *deferred = commit;
      if (!runtimeCalendar) {
        deferred = new Block;
        fastCoordinator.getBody().push_back(deferred);
      }
      cf::CondBranchOp::create(builder, location, isDeferred, deferred,
                               ValueRange{}, switchBlock,
                               ValueRange{selectedBit});
      if (!runtimeCalendar) {
        builder.setInsertionPointToStart(deferred);
        enterDeferred(selectedBit);
      }
    } else {
      cf::BranchOp::create(builder, location, switchBlock,
                           ValueRange{selectedBit});
    }
  } else if (activeBits == 0) {
    // Every owner is deferred: none is swept.
    emitActiveEmpty();
  } else {
    unsigned top = readyLayout.levels - 1;
    auto newBlock = [&](unsigned arguments = 0) {
      Block *block = new Block;
      for (unsigned i = 0; i != arguments; ++i)
        block->addArgument(i64, location);
      fastCoordinator.getBody().push_back(block);
      return block;
    };
    // clearFrom[level](child): clear child's bit in `level`; continue upward
    // while the whole word is empty, then dispatch again.
    SmallVector<Block *> clearFrom(readyLayout.levels, nullptr);
    for (unsigned level = 1; level <= top; ++level)
      clearFrom[level] = newBlock(1);
    for (unsigned level = 1; level <= top; ++level) {
      builder.setInsertionPointToStart(clearFrom[level]);
      Value child = clearFrom[level]->getArgument(0);
      Value parent =
          arith::ShRUIOp::create(builder, location, child, constant(6));
      Value index = ingressWord(parent, readyLayout.offsets[level]);
      Value one = constant(1);
      Value bit = arith::ShLIOp::create(
          builder, location, one,
          arith::AndIOp::create(builder, location, child, constant(63)));
      Value readyWord = loadReadyWordAt(builder, location, ingressSet, index);
      Value next = arith::AndIOp::create(
          builder, location, readyWord,
          arith::XOrIOp::create(builder, location, bit, constant(UINT64_MAX)));
      storeReadyWordAt(builder, location, next, ingressSet, index);
      if (level == top) {
        cf::BranchOp::create(builder, location, dispatch);
        continue;
      }
      Value kept = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, next, constant(0));
      cf::CondBranchOp::create(builder, location, kept, dispatch, ValueRange{},
                               clearFrom[level + 1], ValueRange{parent});
    }
    // Scan the flat top level in order, then descend through the lowest
    // dirty bit of each level to a leaf word.
    Block *activeEmpty = newBlock();
    Block *descend = newBlock(1);
    builder.setInsertionPointToStart(scanReady);
    auto nonzero = [&](Value value) -> Value {
      return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                   value, constant(0));
    };
    const uint64_t span = uint64_t{1} << (6 * top);
    const uint64_t topChildren = (activeBits + span - 1) / span;
    if (hasDeferred && activeBits % span) {
      // A stale ordinary summary still precedes every deferred owner.
      // Nothing runs before descent, so a live leaf here must start
      // with ordinary work (IEEE 1800-2023 4.5).
      Block *ordinary = newBlock();
      cf::CondBranchOp::create(builder, location, nonzero(activeDirty()),
                               ordinary, ValueRange{}, activeEmpty, ValueRange{});
      builder.setInsertionPointToStart(ordinary);
    }
    for (uint64_t word = 0; word * 64 < topChildren; ++word) {
      Value bits = loadReadyWord(builder, location, ingressSet,
                                 readyLayout.offsets[top] + word);
      uint64_t children = topChildren - word * 64;
      if (children < 64)
        bits = arith::AndIOp::create(builder, location, bits,
                                     constant((uint64_t{1} << children) - 1));
      Block *found = newBlock();
      Block *next = children <= 64 ? activeEmpty : newBlock();
      cf::CondBranchOp::create(builder, location,
                               arith::CmpIOp::create(builder, location,
                                                     arith::CmpIPredicate::ne,
                                                     bits, constant(0)),
                               found, ValueRange{}, next, ValueRange{});
      builder.setInsertionPointToStart(found);
      Value lowest = LLVM::CountTrailingZerosOp::create(builder, location, i64,
                                                        bits, true);
      cf::BranchOp::create(
          builder, location, descend,
          ValueRange{arith::AddIOp::create(builder, location, lowest,
                                           constant(word * 64))});
      builder.setInsertionPointToStart(next);
    }
    builder.setInsertionPointToStart(descend);
    Value child = descend->getArgument(0);
    for (unsigned level = top - 1; level != 0; --level) {
      // `child` names a word of `level`.
      Value bits =
          loadReadyWordAt(builder, location, ingressSet,
                          ingressWord(child, readyLayout.offsets[level]));
      Block *lower = newBlock();
      cf::CondBranchOp::create(
          builder, location,
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                bits, constant(0)),
          lower, ValueRange{}, clearFrom[level + 1], ValueRange{child});
      builder.setInsertionPointToStart(lower);
      child = arith::AddIOp::create(
          builder, location,
          LLVM::CountTrailingZerosOp::create(builder, location, i64, bits,
                                             true),
          arith::ShLIOp::create(builder, location, child, constant(6)));
    }
    wordSwitch = newBlock(1);
    Value leaf = loadReadyWordAt(builder, location, ingressSet, child);
    cf::CondBranchOp::create(builder, location, nonzero(leaf), wordSwitch,
                             ValueRange{child}, clearFrom[1], ValueRange{child});
    // A word can wake earlier owners. Poll termination and restart at
    // the lowest dirty word even when only deferred bits remain here.
    afterWord = newBlock(1);
    afterWord->addArgument(i32, location);
    builder.setInsertionPointToStart(afterWord);
    Block *poll = newBlock(), *recheck = newBlock(), *stopping = newBlock();
    cf::CondBranchOp::create(
        builder, location,
        arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq,
            afterWord->getArgument(1),
            llvmConstant(builder, location, i32, TALOS_RT_OK)),
        poll, ValueRange{}, failed, ValueRange{afterWord->getArgument(1)});
    builder.setInsertionPointToStart(poll);
    pollTermination(terminationWord, stopping, recheck, stopped);
    builder.setInsertionPointToStart(recheck);
    Value word = afterWord->getArgument(0);
    Value remaining = loadReadyWordAt(builder, location, ingressSet, word);
    cf::CondBranchOp::create(builder, location, nonzero(remaining), dispatch,
                             ValueRange{}, clearFrom[1], ValueRange{word});
    builder.setInsertionPointToStart(activeEmpty);
    emitActiveEmpty();
  }
  // Every entry policy shares these groups and their local domain proofs.
  auto rankedExecutor = [&](unsigned index) -> StringRef {
    return index < plan.rankedGroupExecutors.size()
               ? StringRef(plan.rankedGroupExecutors[index])
               : StringRef{};
  };
  // Records whose subsumption mask contains each owner bit, computed once:
  // scanning every record per owner is quadratic in the owner count.
  SmallVector<SmallVector<unsigned, 1>> supersedingRecords(ownerCount);
  for (auto [parent, parentRecord] : llvm::enumerate(mergedFragments)) {
    const APInt &members = ownerSubsumptionMasks[parent];
    if (!allowedOwnerMask[parentRecord.bit] || members.isZero())
      continue;
    for (unsigned word = 0; word != members.getNumWords(); ++word)
      for (uint64_t bits = members.getRawData()[word]; bits; bits &= bits - 1)
        supersedingRecords[word * 64 + llvm::countr_zero(bits)].push_back(
            parent);
  }
  // Where one owner's execution continues: dispatch the next ready owner,
  // fail with its status, or stop the generated loop.
  struct OwnerTargets {
    Region *body;
    Value context;
    Value fourStateFallback;
    Block *dispatch;
    Block *failed;
    Block *stopped;
    // The address of the termination word, if this function knows it.
    Value termination;
  };
  const OwnerTargets coordinatorTargets{&fastCoordinator.getBody(),
                                        fastEntry->getArgument(1),
                                        fourStateFallback,
                                        dispatch,
                                        failed,
                                        stopped,
                                        terminationWord};
  // Owner execution code is linear in the owners that share no ranked group.
  // A cyclic island can hold tens of thousands of them, and one coordinator
  // body of that size can neither be divided among backend partitions nor
  // pass through superlinear LLVM transforms. Beyond one segment, emit them
  // in bounded segment functions. A segment can continue with the global
  // minimum ready owner locally, and returns when selection needs the outer
  // coordinator or a runtime scheduling boundary.
  constexpr unsigned segmentShift = 9;
  unsigned directOwners = 0;
  for (auto [recordIndex, record] : llvm::enumerate(mergedFragments))
    directOwners +=
        !swept(record.bit) && !executors[recordIndex].empty() &&
        allowedOwnerMask[record.bit] &&
        (plan.guardSubscriberActors || rankedExecutor(recordIndex).empty());
  const bool segmented = directOwners > (1u << segmentShift);
  struct Segment {
    LLVM::LLVMFuncOp function;
    OwnerTargets targets;
    SmallVector<APInt> cases;
    SmallVector<Block *> destinations;
  };
  std::map<uint64_t, Segment> segments, mixedSegments, readMemberSegments;
  auto segmentFor = [&](uint64_t index, bool readMember = false) -> Segment & {
    auto &table = readMember  ? readMemberSegments
                  : emitMixed ? mixedSegments
                              : segments;
    auto [found, inserted] = table.try_emplace(index);
    Segment &segment = found->second;
    if (!inserted)
      return segment;
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointToEnd(module.getBody());
    segment.function = LLVM::LLVMFuncOp::create(
        builder, location,
        (Twine(functionName) + (readMember ? ".read_member_" : ".segment_") +
         Twine(index) + (emitMixed && !readMember ? ".mixed" : ""))
            .str(),
        LLVM::LLVMFunctionType::get(i32, {pointer, i64, pointer}, false));
    schedule::addEvalRoles(segment.function, schedule::EvalRole::Dispatch);
    if (readMember)
      segment.function->setAttr("passthrough",
                                builder.getStrArrayAttr({"cold", "noinline"}));
    Block *entry = segment.function.addEntryBlock(builder);
    Block *resume = new Block, *segmentFailed = new Block,
          *segmentStopped = new Block;
    segmentFailed->addArgument(i32, location);
    segment.function.getBody().push_back(resume);
    segment.function.getBody().push_back(segmentFailed);
    segment.function.getBody().push_back(segmentStopped);
    builder.setInsertionPointToStart(segmentFailed);
    LLVM::ReturnOp::create(builder, location, segmentFailed->getArgument(0));
    builder.setInsertionPointToStart(segmentStopped);
    LLVM::ReturnOp::create(
        builder, location,
        llvmConstant(builder, location, i32, TALOS_RT_TIER_UNAVAILABLE));
    segment.targets = {&segment.function.getBody(),
                       entry->getArgument(0),
                       entry->getArgument(2),
                       resume,
                       segmentFailed,
                       segmentStopped};
    return segment;
  };
  // The execution of each owner in the coordinator's quiet switch. An owner
  // that the mixed switch has found not revoked runs the same code.
  llvm::DenseMap<unsigned, Block *> quietExecutions;
  // The function that settles exchanges is emitted. It runs rarely.
  bool emitSettling = false;
  // One owner's activation protocol, entered at the builder's insertion
  // point with its pending bit set; it continues at targets.dispatch.
  auto emitOwnerExecution = [&](unsigned recordIndex,
                                const talos_rt_native_merged_fragment &record,
                                const OwnerTargets &targets) {
    // A member of an Active handoff's ranked selection waits while a lower-
    // ranked member is pending: the runtime ran them in rank order, peers
    // between the interrupted body and its continuation (IEEE 1800-2023 4.7).
    // Its bit stays set, and the dispatcher reaches the lower bit first.
    if (recordIndex < plan.handoffPredecessorMasks.size() &&
        !plan.handoffPredecessorMasks[recordIndex].isZero()) {
      Value pending =
          maskedReadyWords(builder, location, ingressSet,
                           plan.handoffPredecessorMasks[recordIndex]);
      Block *run = new Block;
      targets.body->push_back(run);
      cf::CondBranchOp::create(
          builder, location,
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                pending,
                                llvmConstant(builder, location, i64, 0)),
          targets.dispatch, ValueRange{}, run, ValueRange{});
      builder.setInsertionPointToStart(run);
    }
    if (readyLayout.hasSummaries() && !supersedingRecords[record.bit].empty()) {
      Value parents;
      if (guardOwners()) {
        parents = llvmConstant(builder, location, i64, 0);
        for (unsigned parent : supersedingRecords[record.bit]) {
          Value pending = maskedReadyWords(
              builder, location, ingressSet,
              APInt::getOneBitSet(ownerCount, mergedFragments[parent].bit));
          pending = arith::SelectOp::create(
              builder, location, ownerWritableClean(parent, targets.context),
              pending, llvmConstant(builder, location, i64, 0));
          parents = arith::OrIOp::create(builder, location, parents, pending);
        }
      } else {
        APInt superseding(ownerCount, 0);
        for (unsigned parent : supersedingRecords[record.bit])
          superseding.setBit(mergedFragments[parent].bit);
        parents = maskedReadyWords(builder, location, ingressSet, superseding);
      }
      // Suppress the child only when a currently ready parent can actually
      // execute it. The scheduler retains unrelated lower-priority work.
      Value covered = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, parents,
          llvmConstant(builder, location, i64, 0));
      Block *skip = new Block, *uncovered = new Block;
      targets.body->push_back(skip);
      targets.body->push_back(uncovered);
      cf::CondBranchOp::create(builder, location, covered, skip, uncovered);
      builder.setInsertionPointToStart(skip);
      clearIngressMask(APInt::getOneBitSet(ownerCount, record.bit));
      cf::BranchOp::create(builder, location, targets.dispatch);
      builder.setInsertionPointToStart(uncovered);
    }
    if (guardOwners()) {
      Block *clean = new Block, *fine = new Block;
      targets.body->push_back(clean);
      targets.body->push_back(fine);
      cf::CondBranchOp::create(builder, location,
                               ownerWritableClean(recordIndex, targets.context),
                               clean, ValueRange{}, fine, ValueRange{});
      builder.setInsertionPointToStart(fine);
      // Consume only this activation. Exact existing ingress is retained;
      // clock-only full sweeps seed the original clock-triggered fine entries.
      // Do not replay upstream producers after an internal VPI deposit (38.34).
      clearIngressMask(APInt::getOneBitSet(ownerCount, record.bit));
      if (!ownerSubsumptionMasks[recordIndex].isZero()) {
        updateReadyMask(builder, location, schedule::ReadySet::Ingress,
                        readyLayout, plan.ownerFineIngress[recordIndex]);
        cf::BranchOp::create(builder, location, targets.dispatch);
      } else {
        LLVM::StoreOp::create(
            builder, location,
            llvmConstant(builder, location, builder.getI1Type(), 1),
            targets.fourStateFallback, 1);
        if (ownerMayTaintNBA(recordIndex))
          markOwnerNBATaint(recordIndex);
        Value status =
            LLVM::CallOp::create(
                builder, location, TypeRange{i32},
                getNativeRuntimeSymbol(sourceActorEntry),
                ValueRange{targets.context, llvmConstant(builder, location, i32,
                                                         record.actor_slot)})
                .getResult();
        Value ok = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, status,
            llvmConstant(builder, location, i32, TALOS_RT_OK));
        cf::CondBranchOp::create(builder, location, ok, targets.dispatch,
                                 ValueRange{}, targets.failed,
                                 ValueRange{status});
      }
      builder.setInsertionPointToStart(clean);
    }
    if (revocable && targets.body == coordinatorTargets.body &&
        targets.dispatch == coordinatorTargets.dispatch) {
      if (emitMixed) {
        cf::BranchOp::create(builder, location,
                             quietExecutions.lookup(recordIndex));
        return;
      }
      Block *execution = new Block;
      targets.body->push_back(execution);
      cf::BranchOp::create(builder, location, execution);
      builder.setInsertionPointToStart(execution);
      quietExecutions[recordIndex] = execution;
    }
    // A word's mixed function runs only while the runtime has revoked one of
    // its owners. Its other owners call the executors that the quiet function
    // inlines, which would otherwise exist twice.
    auto callExecutor = [&](StringRef name) {
      auto call = LLVM::CallOp::create(builder, location, TypeRange{i32},
                                       SymbolRefAttr::get(context, name),
                                       ValueRange{targets.context});
      if (emitMixed || emitSettling)
        call.setNoInline(true);
      return call.getResult();
    };
    if (mergedTwoStateExecutors[recordIndex].empty()) {
      LLVM::StoreOp::create(
          builder, location,
          llvmConstant(builder, location, builder.getI1Type(), 1),
          targets.fourStateFallback, 1);
      if (ownerMayTaintNBA(recordIndex))
        markOwnerNBATaint(recordIndex);
    }
    auto executor =
        executorSymbols.lookup<LLVM::LLVMFuncOp>(executors[recordIndex]);
    auto twoStateExecutor = executorSymbols.lookup<LLVM::LLVMFuncOp>(
        mergedTwoStateExecutors[recordIndex]);
    auto executorsHave = [&](schedule::Field field) {
      return (executor && ::talos::schedule::has(executor, field)) ||
             (twoStateExecutor &&
              ::talos::schedule::has(twoStateExecutor, field));
    };
    bool convergenceOwner =
        executorsHave(schedule::metadata::evalTier2Convergence);
    // A convergence owner consumes its old dirty bit before executing. Any
    // transition published by the activation then remains queued and drives
    // another local fixpoint iteration. Non-convergence owners retain the
    // clock-kernel rule below, which suppresses their implicit self fanout.
    // A handoff continuation's owner has no fanout; consuming it first keeps
    // a handoff back to itself queued (IEEE 1800-2023 4.7).
    const APInt &subsumedOwnerMask = ownerSubsumptionMasks[recordIndex];
    APInt consumed = subsumedOwnerMask;
    consumed.setBit(record.bit);
    bool consumeFirst =
        convergenceOwner || executorsHave(schedule::Field::EvalHandoffOwner);
    if (consumeFirst)
      clearIngressMask(consumed);
    Value executeStatus;
    if (plan.alwaysKnownOwners.test(recordIndex)) {
      executeStatus = callExecutor(mergedTwoStateExecutors[recordIndex]);
      ::talos::schedule::set<::talos::schedule::Field::EvalProvenTwoStateCall>(
          executeStatus.getDefiningOp(), builder.getUnitAttr());
    } else if (!mergedTwoStateExecutors[recordIndex].empty()) {
      Block *checkPromotion = new Block;
      Block *executeFourState = new Block;
      Block *executeTwoState = new Block;
      Block *executeJoin = new Block;
      executeJoin->addArgument(i32, location);
      targets.body->push_back(checkPromotion);
      targets.body->push_back(executeFourState);
      targets.body->push_back(executeTwoState);
      targets.body->push_back(executeJoin);
      Value ownerBit = llvmConstant(builder, location, i64,
                                    uint64_t{1} << (record.bit % 64));
      Value ownerPending = arith::AndIOp::create(
          builder, location, ownerBit,
          loadMaskWord(builder, location, schedule::EvalMask::PromotionPending,
                       record.bit / 64));
      Value selectedPromotionPending = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, ownerPending,
          llvmConstant(builder, location, i64, 0));
      cf::CondBranchOp::create(builder, location, selectedPromotionPending,
                               checkPromotion, ValueRange{}, executeTwoState,
                               ValueRange{});
      builder.setInsertionPointToStart(checkPromotion);
      Value kernelReady =
          emitOwnerKernelReady(builder, location, recordIndex,
                               clockedKernelOwners.contains(recordIndex), executorSymbols);
      cf::CondBranchOp::create(builder, location, kernelReady, executeTwoState,
                               ValueRange{}, executeFourState, ValueRange{});
      builder.setInsertionPointToStart(executeFourState);
      LLVM::StoreOp::create(
          builder, location,
          llvmConstant(builder, location, builder.getI1Type(), 1),
          targets.fourStateFallback, 1);
      if (ownerMayTaintNBA(recordIndex))
        markOwnerNBATaint(recordIndex);
      Value fourStateStatus = callExecutor(executors[recordIndex]);
      cf::BranchOp::create(builder, location, executeJoin,
                           ValueRange{fourStateStatus});
      builder.setInsertionPointToStart(executeTwoState);
      Value twoStateStatus = callExecutor(mergedTwoStateExecutors[recordIndex]);
      ::talos::schedule::set<::talos::schedule::Field::EvalProvenTwoStateCall>(
          twoStateStatus.getDefiningOp(), builder.getUnitAttr());
      cf::BranchOp::create(builder, location, executeJoin,
                           ValueRange{twoStateStatus});
      builder.setInsertionPointToStart(executeJoin);
      executeStatus = executeJoin->getArgument(0);
    } else {
      executeStatus = callExecutor(executors[recordIndex]);
    }
    if (!consumeFirst)
      clearIngressMask(consumed);
    else if (convergenceOwner && subsumedOwnerMask != 0) {
      Value queuedMembers =
          maskedReadyWords(builder, location, ingressSet, subsumedOwnerMask);
      Value membersPending = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, queuedMembers,
          llvmConstant(builder, location, i64, 0));
      clearIngressMask(subsumedOwnerMask);
      updateReadyMask(builder, location, schedule::ReadySet::Ingress,
                      readyLayout, APInt::getOneBitSet(ownerCount, record.bit),
                      /*clear=*/false, membersPending);
    }
    Value executeOK = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, executeStatus,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    bool mayTerminate =
        (executor &&
         ::talos::schedule::has<schedule::metadata::evalMayTerminate>(
             executor)) ||
        (twoStateExecutor &&
         ::talos::schedule::has<schedule::metadata::evalMayTerminate>(
             twoStateExecutor));
    // A convergence owner may republish itself indefinitely. Poll the
    // branch-only termination word after each member activation, before the
    // coordinator follows the dirty-mask backedge. Waiting for the commit
    // boundary cannot interrupt a genuinely oscillating SCC because that
    // boundary is reachable only after its ready bit becomes clear.
    mayTerminate |= convergenceOwner;
    bool infallible =
        executor &&
        ::talos::schedule::has<schedule::metadata::evalInfallible>(executor) &&
        (!twoStateExecutor ||
         ::talos::schedule::has<schedule::metadata::evalInfallible>(
             twoStateExecutor));
    if (infallible && !mayTerminate) {
      cf::BranchOp::create(builder, location, targets.dispatch);
      return;
    }
    if (!mayTerminate) {
      cf::CondBranchOp::create(builder, location, executeOK, targets.dispatch,
                               ValueRange{}, targets.failed,
                               ValueRange{executeStatus});
      return;
    }
    Block *checkTermination = new Block;
    Block *loadTermination = new Block;
    targets.body->push_back(checkTermination);
    if (loadTermination)
      targets.body->push_back(loadTermination);
    cf::CondBranchOp::create(builder, location, executeOK, checkTermination,
                             ValueRange{}, targets.failed,
                             ValueRange{executeStatus});
    builder.setInsertionPointToStart(checkTermination);
    pollTermination(targets.termination, loadTermination, targets.dispatch,
                    targets.stopped);
  };
  // Call a ranked group at the builder's insertion point, then continue at
  // targets.dispatch; `poll` is an empty block of targets.body.
  auto emitRankedCall = [&](StringRef ranked, const OwnerTargets &targets,
                            Block *poll) {
    LLVM::CallOp::create(builder, location, TypeRange{},
                         SymbolRefAttr::get(context, ranked),
                         ValueRange{targets.context});
    // Finite sweeps return here even for a true oscillator. Consume no
    // owner after the call: backward publications belong to the next
    // activation. Termination is polled at this real group boundary.
    pollTermination(targets.termination, poll, targets.dispatch,
                    targets.stopped);
  };
  auto finishSegment = [&](Segment &segment) {
    // A segment runs one owner and returns: the coordinator selects the
    // next one (Active owners of a multi-word set are swept by word).
    builder.setInsertionPointToStart(segment.targets.dispatch);
    LLVM::ReturnOp::create(builder, location,
                           llvmConstant(builder, location, i32, TALOS_RT_OK));
    builder.setInsertionPointToEnd(&segment.function.getBody().front());
    LLVM::SwitchOp::create(
        builder, location, segment.function.getArgument(1),
        segment.targets.stopped, ValueRange{}, segment.cases,
        segment.destinations,
        SmallVector<ValueRange>(segment.cases.size(), ValueRange{}),
        ArrayRef<int32_t>{});
    // Infallible owners never branch to the failure exit. Do not leave an
    // unreachable block for later lowering to skip.
    for (Block *exit : {segment.targets.dispatch, segment.targets.failed})
      if (exit->hasNoPredecessors())
        exit->erase();
  };
  llvm::StringMap<Block *> rankedEntries;
  // The coordinator's owner switch of the current form, at the end of
  // `form`: the owners no word function sweeps.
  auto emitOwnerSwitch = [&](Block *form) {
    SmallVector<APInt> cases;
    SmallVector<Block *> destinations;
    SmallVector<ValueRange> destinationOperands;
    for (auto [recordIndex, record] : llvm::enumerate(mergedFragments)) {
      if (swept(record.bit) || executors[recordIndex].empty())
        continue;
      if (!allowedOwnerMask[record.bit])
        continue;
      StringRef ranked = rankedExecutor(recordIndex);
      if (!ranked.empty() && !plan.guardSubscriberActors) {
        auto [entry, inserted] = rankedEntries.try_emplace(ranked, nullptr);
        if (inserted) {
          Block *execute = new Block, *poll = new Block;
          fastCoordinator.getBody().push_back(execute);
          fastCoordinator.getBody().push_back(poll);
          entry->second = execute;
          builder.setInsertionPointToStart(execute);
          emitRankedCall(ranked, coordinatorTargets, poll);
        }
        cases.push_back(APInt(64, record.bit));
        destinations.push_back(entry->second);
        destinationOperands.push_back(ValueRange{});
        continue;
      }
      // Owners above one segment execute in their segment function.
      Segment *segment =
          segmented ? &segmentFor(record.bit >> segmentShift) : nullptr;
      const OwnerTargets &targets =
          segment ? segment->targets : coordinatorTargets;
      Block *execute = new Block;
      targets.body->push_back(execute);
      if (segment) {
        segment->cases.push_back(APInt(64, record.bit));
        segment->destinations.push_back(execute);
      } else {
        cases.push_back(APInt(64, record.bit));
        destinations.push_back(execute);
        destinationOperands.push_back(ValueRange{});
      }
      builder.setInsertionPointToStart(execute);
      emitOwnerExecution(recordIndex, record, targets);
    }
    Block *otherOwner = stopped;
    if (segmented) {
      // A segmented owner bit selects its segment; the segment's own switch
      // stops on a bit that names no owner, exactly as the coordinator does.
      otherOwner = new Block;
      fastCoordinator.getBody().push_back(otherOwner);
      SmallVector<APInt> segmentCases;
      SmallVector<Block *> segmentCalls;
      for (auto &[index, segment] : emitMixed ? mixedSegments : segments) {
        finishSegment(segment);
        Block *call = new Block;
        fastCoordinator.getBody().push_back(call);
        builder.setInsertionPointToStart(call);
        Value status =
            LLVM::CallOp::create(
                builder, location, segment.function,
                ValueRange{fastEntry->getArgument(1), bit, fourStateFallback})
                .getResult();
        Value ok = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, status,
            llvmConstant(builder, location, i32, TALOS_RT_OK));
        cf::CondBranchOp::create(builder, location, ok, dispatch, ValueRange{},
                                 failed, ValueRange{status});
        segmentCases.push_back(APInt(64, index));
        segmentCalls.push_back(call);
      }
      builder.setInsertionPointToStart(otherOwner);
      Value segmentIndex = arith::ShRUIOp::create(
          builder, location, bit,
          llvmConstant(builder, location, i64, segmentShift));
      LLVM::SwitchOp::create(
          builder, location, segmentIndex, stopped, ValueRange{}, segmentCases,
          segmentCalls,
          SmallVector<ValueRange>(segmentCases.size(), ValueRange{}),
          ArrayRef<int32_t>{});
    }
    builder.setInsertionPointToEnd(form);
    LLVM::SwitchOp::create(builder, location, bit, otherOwner, ValueRange{},
                           cases, destinations, destinationOperands,
                           ArrayRef<int32_t>{});
  };
  SmallVector<Block *, 2> switchForms;
  if (revocable) {
    Block *quiet = new Block, *mixed = new Block;
    fastCoordinator.getBody().push_back(quiet);
    fastCoordinator.getBody().push_back(mixed);
    switchForms = {quiet, mixed};
    builder.setInsertionPointToEnd(switchBlock);
    cf::CondBranchOp::create(builder, location, unitMixed(switchUnit), mixed,
                             quiet);
    emitOwnerSwitch(quiet);
    emitMixed = true;
    emitOwnerSwitch(mixed);
    emitMixed = false;
  } else {
    emitOwnerSwitch(switchBlock);
  }
  // Without deferred owners a sweep leaves the switch unreachable. With them,
  // a runtime calendar's commit path branches here only once it is emitted.
  // The block branches to its forms, and they switch on its argument: drop
  // every reference among them before erasing any.
  if (!hasDeferred && switchBlock->hasNoPredecessors()) {
    switchForms.push_back(switchBlock);
    for (Block *block : switchForms)
      block->dropAllReferences();
    assert(bit.use_empty() && "only the switch forms select by owner bit");
    for (Block *block : switchForms)
      block->erase();
  }

  // The word sweep's executors: one function per leaf word that holds Active
  // owners. It tests and runs them in rank order (lowest bit first; a ranked
  // group runs at its first member in the word and executes all of its
  // pending members), so it performs exactly the evaluations the per-owner
  // selection would (IEEE 1800-2023 4.5). A publication to an earlier word
  // sets that word's dirty bit, and the coordinator runs it next; within a
  // word the backward owner runs at the next visit. Both are Active-region
  // orders (4.7).
  if (wordSwitch) {
    DenseMap<uint32_t, unsigned> bitRecords;
    for (auto [recordIndex, record] : llvm::enumerate(mergedFragments))
      bitRecords.try_emplace(record.bit, recordIndex);
    SmallVector<APInt> wordCases;
    SmallVector<Block *> wordCalls;
    for (uint64_t word = 0; word * 64 < activeBits; ++word) {
      struct Item {
        StringRef ranked;
        uint64_t mask;
        std::optional<unsigned> record;
      };
      SmallVector<Item> items;
      llvm::StringMap<size_t> rankedItems;
      bool consecutiveReadRanks = false;
      for (uint64_t owner = word * 64,
                    end = std::min<uint64_t>(activeBits, word * 64 + 64);
           owner != end; ++owner) {
        uint64_t mask = uint64_t{1} << (owner % 64);
        auto found = bitRecords.find(owner);
        // A pending owner without an executor stops the generated loop, as
        // the per-owner switch does.
        if (found == bitRecords.end() || executors[found->second].empty() ||
            !allowedOwnerMask[owner]) {
          items.push_back({StringRef{}, mask, std::nullopt});
          continue;
        }
        StringRef ranked = rankedExecutor(found->second);
        // A call-free ranked executor already examines every member's ready
        // bit. Adjacent entries for that executor share a single invocation.
        // Keep their individual ranks available for an observed writer.
        if (plan.cacheReadOwnerGuard && !ranked.empty() && !items.empty() &&
            items.back().ranked == ranked) {
          items.back().mask |= mask;
          consecutiveReadRanks = true;
          continue;
        }
        if (ranked.empty() || plan.guardSubscriberActors) {
          items.push_back({ranked, mask, found->second});
          continue;
        }
        auto [item, inserted] = rankedItems.try_emplace(ranked, items.size());
        if (inserted)
          items.push_back({ranked, mask, std::nullopt});
        else
          items[item->second].mask |= mask;
      }
      // The gate tests the whole last word when no owner is deferred. A bit
      // past the last owner names none and stops, as the switch's default.
      if (!hasDeferred && activeBits % 64 != 0 && activeBits / 64 == word)
        items.push_back({StringRef{}, ~((uint64_t{1} << (activeBits % 64)) - 1),
                         std::nullopt});
      // The word's function in the current form (see `revocable`).
      auto emitWordFunction = [&]() -> LLVM::LLVMFuncOp {
        OpBuilder::InsertionGuard guard(builder);
        builder.setInsertionPointToEnd(module.getBody());
        auto function = LLVM::LLVMFuncOp::create(
            builder, location,
            (Twine(functionName) + ".word_" + Twine(word) +
             (emitMixed ? ".mixed" : ""))
                .str(),
            LLVM::LLVMFunctionType::get(i32, {pointer, pointer}, false));
        // The words are separate functions to bound the size of one function.
        // Each has one caller, which would take in all of them again.
        if (activeBits > 64)
          function.setNoInline(true);
        schedule::addEvalRoles(function, schedule::EvalRole::Dispatch);
        Block *entry = function.addEntryBlock(builder);
        Block *wordFailed = new Block, *wordStopped = new Block;
        wordFailed->addArgument(i32, location);
        function.getBody().push_back(wordFailed);
        function.getBody().push_back(wordStopped);
        builder.setInsertionPointToStart(wordFailed);
        LLVM::ReturnOp::create(builder, location, wordFailed->getArgument(0));
        builder.setInsertionPointToStart(wordStopped);
        LLVM::ReturnOp::create(
            builder, location,
            llvmConstant(builder, location, i32, TALOS_RT_TIER_UNAVAILABLE));
        Value wordContext = entry->getArgument(0);
        Block *current = entry;
        // Read plans retain an individual fallback for each actor. Dispatch a
        // sparse word by set bit and share the post-execution check. Reload the
        // word after each activation: later ranks woken by it run in this pass,
        // and earlier ranks (including its own) wait for the next sweep (4.5).
        // A word full of individually dispatched owners can see many active
        // bits on one edge. Skip empty eight-owner groups, then test each
        // occupied group in source rank order without an indirect branch per
        // owner. Every test reloads live ingress after its predecessor runs.
        constexpr int groupSize = 8;
        // An ordinary word can also have many distinct ranked executors.
        // Test their combined trigger mask before walking an idle group. If
        // any member is ready, its successors still read the live word after
        // every activation, including publications made in the same sweep.
        bool grouped =
            plan.guardSubscriberActors
                ? llvm::count_if(items,
                                 [](const Item &item) {
                                   return item.record && item.ranked.empty();
                                 }) >= 4 * groupSize
                : items.size() >= 2 * groupSize;
        bool sparse = plan.guardSubscriberActors && items.size() >= 16 &&
                      !grouped && !consecutiveReadRanks;
        Block *groupEnd = nullptr;
        Block *finished = nullptr, *advance = nullptr, *postExecution = nullptr;
        SmallVector<Block *> sparseExecutors;
        if (sparse) {
          auto makeBlock = [&] {
            auto *block = new Block;
            function.getBody().push_back(block);
            return block;
          };
          Block *select = makeBlock();
          finished = makeBlock();
          advance = makeBlock();
          postExecution = (prioritySignalHandoff || plan.hasOrderedNBA)
                              ? makeBlock()
                              : advance;
          select->addArgument(i64, location);
          builder.setInsertionPointToEnd(entry);
          cf::BranchOp::create(
              builder, location, select,
              ValueRange{llvmConstant(builder, location, i64, UINT64_MAX)});
          builder.setInsertionPointToStart(select);
          Value available = arith::AndIOp::create(
              builder, location, select->getArgument(0),
              loadReadyWord(builder, location, ingressSet, word));
          Value first = LLVM::CountTrailingZerosOp::create(
              builder, location, i64, available, false);
          // cttz(0) == 64 takes the default exit. Only set-bit cases reach
          // advance, so its shift count is always in [0, 63].
          SmallVector<APInt> bits;
          SmallVector<Block *> actions;
          for (const auto &item : items) {
            Block *action = makeBlock();
            sparseExecutors.push_back(action);
            for (uint64_t mask = item.mask; mask; mask &= mask - 1) {
              bits.emplace_back(64, llvm::countr_zero(mask));
              actions.push_back(action);
            }
          }
          LLVM::SwitchOp::create(
              builder, location, first, finished, ValueRange{}, bits, actions,
              SmallVector<ValueRange>(bits.size(), ValueRange{}));
          builder.setInsertionPointToStart(advance);
          Value remaining = arith::ShLIOp::create(
              builder, location,
              llvmConstant(builder, location, i64, UINT64_MAX - 1), first);
          cf::BranchOp::create(builder, location, select,
                               ValueRange{remaining});
        }
        auto emitInterOwnerCheck = [&](Block *check, Block *next) {
          builder.setInsertionPointToStart(check);
          // The coordinator's order: a queue failure before a handoff.
          if (plan.hasOrderedNBA) {
            Value status = LLVM::LoadOp::create(
                builder, location, i32, evalNBAQueueField(builder, location, 3),
                4);
            Block *proceed = next;
            if (prioritySignalHandoff) {
              proceed = new Block;
              function.getBody().push_back(proceed);
            }
            cf::CondBranchOp::create(
                builder, location,
                arith::CmpIOp::create(
                    builder, location, arith::CmpIPredicate::eq, status,
                    llvmConstant(builder, location, i32, TALOS_RT_OK)),
                proceed, ValueRange{}, wordFailed, ValueRange{status});
            if (prioritySignalHandoff)
              builder.setInsertionPointToStart(proceed);
          }
          if (prioritySignalHandoff) {
            Value signal =
                LLVM::CallOp::create(
                    builder, location, TypeRange{i32},
                    SymbolRefAttr::get(context,
                                       getNativeRuntimeSymbol(
                                           NativeRuntimeEntry::
                                               SchedulerPrioritySignalPending)),
                    ValueRange{wordContext})
                    .getResult();
            Value pendingSignal = arith::CmpIOp::create(
                builder, location, arith::CmpIPredicate::ne, signal,
                llvmConstant(builder, location, i32, 0));
            cf::CondBranchOp::create(
                builder, location, pendingSignal, wordFailed,
                ValueRange{llvmConstant(builder, location, i32,
                                        TALOS_RT_AOT_CHECKPOINT)},
                next, ValueRange{});
          }
        };
        for (auto [index, item] : llvm::enumerate(items)) {
          Block *execute, *next;
          if (sparse) {
            execute = sparseExecutors[index];
            next = advance;
          } else {
            builder.setInsertionPointToEnd(current);
            if (grouped && index % groupSize == 0) {
              auto group = ArrayRef(items).slice(
                  index, std::min<size_t>(groupSize, items.size() - index));
              uint64_t mask = 0;
              for (const Item &member : group)
                mask |= member.mask;
              auto *test = new Block;
              groupEnd = new Block;
              function.getBody().push_back(test);
              function.getBody().push_back(groupEnd);
              Value readyWord =
                  loadReadyWord(builder, location, ingressSet, word);
              Value candidates = arith::AndIOp::create(
                  builder, location, readyWord,
                  llvmConstant(builder, location, i64, mask));
              Value nonempty = arith::CmpIOp::create(
                  builder, location, arith::CmpIPredicate::ne, candidates,
                  llvmConstant(builder, location, i64, 0));
              cf::CondBranchOp::create(builder, location, nonempty, test,
                                       groupEnd);
              builder.setInsertionPointToEnd(test);
            }
            execute = new Block;
            bool lastInGroup = grouped && ((index + 1) % groupSize == 0 ||
                                           index + 1 == items.size());
            next = lastInGroup ? groupEnd : new Block;
            function.getBody().push_back(execute);
            if (!lastInGroup)
              function.getBody().push_back(next);
            Value ready = loadReadyWord(builder, location, ingressSet, word);
            Value pending = arith::AndIOp::create(
                builder, location, ready,
                llvmConstant(builder, location, i64, item.mask));
            cf::CondBranchOp::create(
                builder, location,
                arith::CmpIOp::create(builder, location,
                                      arith::CmpIPredicate::ne, pending,
                                      llvmConstant(builder, location, i64, 0)),
                execute, ValueRange{}, next, ValueRange{});
          }
          // A priority signal or a queue failure returns to the coordinator
          // before executing another owner. It performs the last check itself.
          Block *continuation =
              sparse ? (index + 1 == items.size() ? finished : postExecution)
                     : next;
          if ((sparse ? index == 0
                      : (index + 1 != items.size() &&
                         (!item.ranked.empty() || item.record))) &&
              (prioritySignalHandoff || plan.hasOrderedNBA)) {
            if (!sparse) {
              continuation = new Block;
              function.getBody().push_back(continuation);
            }
            emitInterOwnerCheck(continuation, next);
          }
          builder.setInsertionPointToStart(execute);
          const OwnerTargets targets{
              &function.getBody(), wordContext, entry->getArgument(1),
              continuation,        wordFailed,  wordStopped};
          if (!item.ranked.empty() && plan.guardSubscriberActors) {
            // A pure group contains no foreign calls and polls its original
            // ready bits. If any member must publish, process this one ready
            // owner through its individual guard; the other pending bits retain
            // their rank.
            auto guard = rankedGuards.find(item.ranked);
            assert(guard != rankedGuards.end());
            Block *fast = new Block, *individual = new Block;
            function.getBody().push_back(fast);
            function.getBody().push_back(individual);
            cf::CondBranchOp::create(builder, location,
                                     guardClean(guard->second.first,
                                                guard->second.second,
                                                wordContext),
                                     fast, individual);
            builder.setInsertionPointToStart(fast);
            LLVM::CallOp::create(builder, location, TypeRange{},
                                 SymbolRefAttr::get(context, item.ranked),
                                 ValueRange{wordContext});
            cf::BranchOp::create(builder, location, continuation);
            builder.setInsertionPointToStart(individual);
            // LRM 4.5, 4.10, 38.36.1. A callback can change the watched
            // set, wake later ranks, or finish. On the observed path retest
            // ingress and the individual writer at each original rank.
            uint64_t pendingRanks = item.mask;
            bool multiple = !llvm::has_single_bit(pendingRanks);
            while (pendingRanks) {
              unsigned bit = llvm::countr_zero(pendingRanks);
              pendingRanks &= pendingRanks - 1;
              unsigned record = bitRecords.lookup(word * 64 + bit);
              Block *resume = continuation;
              if (pendingRanks) {
                resume = new Block;
                function.getBody().push_back(resume);
              }
              Block *after = resume;
              if (multiple) {
                auto *runMember = new Block;
                function.getBody().push_back(runMember);
                Value readyWord =
                    loadReadyWord(builder, location, ingressSet, word);
                Value ready = arith::AndIOp::create(
                    builder, location, readyWord,
                    llvmConstant(builder, location, i64, uint64_t{1} << bit));
                Value active = arith::CmpIOp::create(
                    builder, location, arith::CmpIPredicate::ne, ready,
                    llvmConstant(builder, location, i64, 0));
                cf::CondBranchOp::create(builder, location, active, runMember,
                                         resume);
                if (pendingRanks &&
                    (prioritySignalHandoff || plan.hasOrderedNBA)) {
                  after = new Block;
                  function.getBody().push_back(after);
                  emitInterOwnerCheck(after, resume);
                }
                builder.setInsertionPointToStart(runMember);
              }
              OwnerTargets memberTargets = targets;
              memberTargets.dispatch = after;
              if (plan.cacheReadOwnerGuard) {
                // Share the exact member implementations in a cold segment.
                // Its switch executes only for a group with a watched writer.
                auto &segment = segmentFor(word, true);
                uint64_t owner = mergedFragments[record].bit;
                Block *action = new Block;
                segment.targets.body->push_back(action);
                segment.cases.emplace_back(64, owner);
                segment.destinations.push_back(action);
                {
                  OpBuilder::InsertionGuard guard(builder);
                  builder.setInsertionPointToStart(action);
                  emitOwnerExecution(record, mergedFragments[record],
                                     segment.targets);
                }
                Value status =
                    LLVM::CallOp::create(
                        builder, location, segment.function,
                        ValueRange{wordContext,
                                   llvmConstant(builder, location, i64, owner),
                                   entry->getArgument(1)})
                        .getResult();
                Value ok = arith::CmpIOp::create(
                    builder, location, arith::CmpIPredicate::eq, status,
                    llvmConstant(builder, location, i32, TALOS_RT_OK));
                cf::CondBranchOp::create(builder, location, ok, after,
                                         ValueRange{}, wordFailed,
                                         ValueRange{status});
              } else {
                emitOwnerExecution(record, mergedFragments[record],
                                   memberTargets);
              }
              if (pendingRanks)
                builder.setInsertionPointToStart(resume);
            }
          } else if (!item.ranked.empty()) {
            // The coordinator polls termination after the word (see afterWord).
            LLVM::CallOp::create(builder, location, TypeRange{},
                                 SymbolRefAttr::get(context, item.ranked),
                                 ValueRange{wordContext});
            cf::BranchOp::create(builder, location, continuation);
          } else if (item.record) {
            emitOwnerExecution(*item.record, mergedFragments[*item.record],
                               targets);
          } else {
            cf::BranchOp::create(builder, location, wordStopped);
          }
          current = next;
        }
        builder.setInsertionPointToEnd(sparse ? finished : current);
        LLVM::ReturnOp::create(
            builder, location,
            llvmConstant(builder, location, i32, TALOS_RT_OK));
        for (Block *exit : {wordFailed, wordStopped})
          if (exit->hasNoPredecessors())
            exit->erase();
        return function;
      };
      Block *call = new Block;
      fastCoordinator.getBody().push_back(call);
      auto emitWordCall = [&](Block *block, LLVM::LLVMFuncOp function) {
        builder.setInsertionPointToStart(block);
        Value status =
            LLVM::CallOp::create(
                builder, location, function,
                ValueRange{fastEntry->getArgument(1), fourStateFallback})
                .getResult();
        cf::BranchOp::create(builder, location, afterWord,
                             ValueRange{wordSwitch->getArgument(0), status});
      };
      if (revocable) {
        // One test per word visit selects the form; the quiet form tests
        // no owner.
        LLVM::LLVMFuncOp quietFunction = emitWordFunction();
        emitMixed = true;
        LLVM::LLVMFuncOp mixedFunction = emitWordFunction();
        emitMixed = false;
        Block *quiet = new Block, *mixed = new Block;
        fastCoordinator.getBody().push_back(quiet);
        fastCoordinator.getBody().push_back(mixed);
        builder.setInsertionPointToStart(call);
        cf::CondBranchOp::create(builder, location, unitMixed(word), mixed,
                                 quiet);
        emitWordCall(quiet, quietFunction);
        emitWordCall(mixed, mixedFunction);
      } else {
        emitWordCall(call, emitWordFunction());
      }
      wordCases.push_back(APInt(64, word));
      wordCalls.push_back(call);
    }
    for (auto &[word, segment] : readMemberSegments)
      finishSegment(segment);
    builder.setInsertionPointToStart(wordSwitch);
    LLVM::SwitchOp::create(
        builder, location, wordSwitch->getArgument(0), stopped, ValueRange{},
        wordCases, wordCalls,
        SmallVector<ValueRange>(wordCases.size(), ValueRange{}),
        ArrayRef<int32_t>{});
  }

  // Two always_comb blocks can wake each other forever, each with a default
  // that it overrides, although neither ends with new values. IEEE
  // 1800-2023 4.7 lets a block arm its wait again after the writes of the
  // other, and then a change that is gone by that time wakes nothing (9.4.2).
  // Run the owners of each such cycle one by one. Drop the wake of a filtered
  // owner that has run several times in a row while the state it waits for was
  // the same each time. Time does not advance here.
  auto emitSettle = [&] {
    OpBuilder::InsertionGuard guard(builder);
    llvm::SaveAndRestore settling(emitSettling, true);
    builder.setInsertionPointToEnd(module.getBody());
    auto function = LLVM::LLVMFuncOp::create(
        builder, location, settleName,
        LLVM::LLVMFunctionType::get(i64, {pointer}, false));
    function.setLinkage(LLVM::Linkage::Internal);
    schedule::addEvalRoles(function, schedule::EvalRole::Dispatch);
    function->setAttr("passthrough",
                      builder.getStrArrayAttr({"cold", "noinline"}));
    Block *entry = function.addEntryBlock(builder);
    Region &body = function.getBody();
    auto newBlock = [&] {
      auto *block = new Block;
      body.push_back(block);
      return block;
    };
    Block *leave = newBlock();
    leave->addArgument(i32, location);
    Block *stopSettling = newBlock();
    auto constant = [&](uint64_t value) {
      return llvmConstant(builder, location, i64, value);
    };
    auto isNot = [&](Value value, Value other) -> Value {
      return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                   value, other);
    };
    builder.setInsertionPointToStart(entry);
    Value slotCount = llvmConstant(builder, location, i32, 1);
    auto slot = [&](Type type) -> Value {
      return LLVM::AllocaOp::create(builder, location, pointer, type, slotCount,
                                    8);
    };
    Type i1 = builder.getI1Type();
    Value fallback = slot(i1), steps = slot(i64);
    LLVM::StoreOp::create(builder, location,
                          llvmConstant(builder, location, i1, 0), fallback, 1);
    // A loop compares the inner part of a wide range, such as that of an array.
    // The copy is not on the stack, and the cycles share it one after another.
    constexpr uint64_t strideBytes = 64, wideBits = 4096;
    auto stride = VectorType::get({strideBytes / 8}, i64);
    std::string copiesName = (Twine(settleName) + "_copies").str();
    uint64_t copyBytes = 0;
    LLVM::GlobalOp copies;
    for (const NativeExchangeCycle &cycle : plan.exchangeCycles) {
      // The comparisons of each filter: slots for a copy of its state, and the
      // number of comparisons in a row that found it unchanged.
      struct Piece {
        schedule::StatePlane plane;
        uint64_t byte, mask;
        unsigned bits;
        Value copy;
      };
      struct WidePiece {
        schedule::StatePlane plane;
        uint64_t byte, strides, copyByte;
      };
      DenseMap<unsigned, std::pair<SmallVector<Piece>, Value>> filters;
      DenseMap<unsigned, SmallVector<WidePiece, 0>> wide;
      uint64_t usedBytes = 0;
      OpBuilder::InsertPoint at = builder.saveInsertionPoint();
      builder.setInsertionPointAfterValue(steps);
      for (const NativeExchangeCycle::Filter &filter : cycle.filters) {
        auto &[pieces, repeats] = filters[filter.owner];
        repeats = slot(i64);
        for (const NativeExchangeCycle::Range &range : filter.ranges)
          for (auto plane :
               {schedule::StatePlane::Value, schedule::StatePlane::Unknown}) {
            if (plane == schedule::StatePlane::Unknown && !range.fourState)
              continue;
            uint64_t low = range.bitOffset, end = low + range.bitWidth;
            while (low < end) {
              if (low % 8 == 0 && end - low >= wideBits) {
                uint64_t strides = (end - low) / (strideBytes * 8);
                wide[filter.owner].push_back(
                    {plane, low / 8, strides, usedBytes});
                usedBytes += strides * strideBytes;
                low += strides * strideBytes * 8;
                continue;
              }
              uint64_t byte = low / 8, left = (end - byte * 8 + 7) / 8;
              unsigned bits = 8 * llvm::bit_floor(std::min<uint64_t>(left, 8));
              uint64_t from = low - byte * 8,
                       to = std::min<uint64_t>(end - byte * 8, bits);
              uint64_t mask = llvm::maskTrailingOnes<uint64_t>(to) &
                              ~llvm::maskTrailingOnes<uint64_t>(from);
              pieces.push_back({plane, byte, mask, bits, slot(i64)});
              low = byte * 8 + to;
            }
          }
      }
      builder.restoreInsertionPoint(at);
      if (usedBytes && !copies) {
        OpBuilder::InsertionGuard guard(builder);
        builder.setInsertionPointToStart(module.getBody());
        copies = LLVM::GlobalOp::create(
            builder, location, LLVM::LLVMArrayType::get(builder.getI8Type(), 1),
            /*isConstant=*/false, LLVM::Linkage::Internal, copiesName,
            Attribute{}, strideBytes);
      }
      copyBytes = std::max(copyBytes, usedBytes);
      LLVM::StoreOp::create(builder, location,
                            constant(16 * cycle.owners.size() + 256), steps, 8);
      for (const NativeExchangeCycle::Filter &filter : cycle.filters)
        LLVM::StoreOp::create(builder, location, constant(0),
                              filters[filter.owner].second, 8);
      Block *loop = newBlock(), *choose = newBlock(), *settled = newBlock();
      cf::BranchOp::create(builder, location, loop);
      builder.setInsertionPointToStart(loop);
      if (prioritySignalHandoff) {
        // The coordinator hands off before the next owner.
        Value pending =
            LLVM::CallOp::create(
                builder, location, TypeRange{i32},
                getNativeRuntimeCallee(
                    context,
                    NativeRuntimeEntry::SchedulerPrioritySignalPending),
                ValueRange{entry->getArgument(0)})
                .getResult();
        Block *run = newBlock();
        Value zero = llvmConstant(builder, location, i32, 0);
        Value handoff = isNot(pending, zero);
        Value ok = llvmConstant(builder, location, i32, TALOS_RT_OK);
        cf::CondBranchOp::create(builder, location, handoff, leave,
                                 ValueRange{ok}, run, ValueRange{});
        builder.setInsertionPointToStart(run);
      }
      Value left = LLVM::LoadOp::create(builder, location, i64, steps, 8);
      left = arith::SubIOp::create(builder, location, left, constant(1));
      LLVM::StoreOp::create(builder, location, left, steps, 8);
      cf::CondBranchOp::create(builder, location, isNot(left, constant(0)),
                               choose, ValueRange{}, settled, ValueRange{});
      // The lowest ready owner of the cycle runs next.
      builder.setInsertionPointToStart(choose);
      std::map<uint64_t, uint64_t> words;
      for (unsigned owner : cycle.owners)
        if (!executors[owner].empty() &&
            allowedOwnerMask[mergedFragments[owner].bit])
          words[mergedFragments[owner].bit / 64] |=
              uint64_t{1} << (mergedFragments[owner].bit % 64);
      Block *select = newBlock();
      select->addArgument(i64, location);
      for (auto [word, mask] : words) {
        Value ready = loadReadyWord(builder, location, ingressSet, word);
        ready = arith::AndIOp::create(builder, location, ready, constant(mask));
        Block *found = newBlock(), *other = newBlock();
        cf::CondBranchOp::create(builder, location, isNot(ready, constant(0)),
                                 found, ValueRange{}, other, ValueRange{});
        builder.setInsertionPointToStart(found);
        Value lowest = LLVM::CountTrailingZerosOp::create(builder, location,
                                                          i64, ready, true);
        lowest = arith::AddIOp::create(builder, location, lowest,
                                       constant(word * 64));
        cf::BranchOp::create(builder, location, select, ValueRange{lowest});
        builder.setInsertionPointToStart(other);
      }
      cf::BranchOp::create(builder, location, settled);
      const OwnerTargets targets{&body, entry->getArgument(0), fallback, loop,
                                 leave, stopSettling,          {}};
      SmallVector<APInt> cases;
      SmallVector<Block *> destinations;
      for (unsigned owner : cycle.owners) {
        const talos_rt_native_merged_fragment &record = mergedFragments[owner];
        if (executors[owner].empty() || !allowedOwnerMask[record.bit])
          continue;
        cases.emplace_back(64, record.bit);
        destinations.push_back(newBlock());
        builder.setInsertionPointToStart(destinations.back());
        if (auto found = filters.find(owner); found != filters.end()) {
          auto &[pieces, repeats] = found->second;
          // This owner may have to wait for others (see emitOwnerExecution).
          // It must run now, or the comparison says nothing about its run.
          APInt earlier(ownerCount, 0);
          if (owner < plan.handoffPredecessorMasks.size())
            earlier |= plan.handoffPredecessorMasks[owner];
          for (unsigned parent : supersedingRecords[record.bit])
            earlier.setBit(mergedFragments[parent].bit);
          if (!earlier.isZero()) {
            Value pending =
                maskedReadyWords(builder, location, ingressSet, earlier);
            Block *run = newBlock();
            cf::CondBranchOp::create(builder, location,
                                     isNot(pending, constant(0)), settled,
                                     ValueRange{}, run, ValueRange{});
            builder.setInsertionPointToStart(run);
          }
          Value changed = constant(0);
          for (const Piece &piece : pieces) {
            Value value = schedule::NativeStateLoadOp::create(
                builder, location, builder.getIntegerType(piece.bits),
                piece.plane, Value{}, piece.byte, 1);
            if (piece.bits != 64)
              value = arith::ExtUIOp::create(builder, location, i64, value);
            value = arith::AndIOp::create(builder, location, value,
                                          constant(piece.mask));
            Value old =
                LLVM::LoadOp::create(builder, location, i64, piece.copy, 8);
            LLVM::StoreOp::create(builder, location, value, piece.copy, 8);
            Value difference =
                arith::XOrIOp::create(builder, location, value, old);
            changed =
                arith::OrIOp::create(builder, location, changed, difference);
          }
          for (const WidePiece &piece : wide.lookup(owner)) {
            Block *next = newBlock(), *done = newBlock();
            next->addArguments({i64, stride}, {location, location});
            Value none = LLVM::ZeroOp::create(builder, location, stride);
            Value base = LLVM::AddressOfOp::create(builder, location, pointer,
                                                   copiesName);
            cf::BranchOp::create(builder, location, next,
                                 ValueRange{constant(0), none});
            builder.setInsertionPointToStart(next);
            Value offset = next->getArgument(0);
            Value value = schedule::NativeStateLoadOp::create(
                builder, location, stride, piece.plane, offset, piece.byte, 1);
            Value slot = LLVM::GEPOp::create(builder, location, pointer,
                                             builder.getI8Type(), base,
                                             ArrayRef<LLVM::GEPArg>{offset});
            slot = LLVM::GEPOp::create(
                builder, location, pointer, builder.getI8Type(), slot,
                ArrayRef<LLVM::GEPArg>{static_cast<int32_t>(piece.copyByte)});
            Value old =
                LLVM::LoadOp::create(builder, location, stride, slot, 8);
            LLVM::StoreOp::create(builder, location, value, slot, 8);
            Value difference =
                arith::XOrIOp::create(builder, location, value, old);
            difference = arith::OrIOp::create(builder, location,
                                              next->getArgument(1), difference);
            offset = arith::AddIOp::create(builder, location, offset,
                                           constant(strideBytes));
            Value more = isNot(offset, constant(piece.strides * strideBytes));
            cf::CondBranchOp::create(builder, location, more, next,
                                     ValueRange{offset, difference}, done,
                                     ValueRange{});
            builder.setInsertionPointToStart(done);
            difference = LLVM::vector_reduce_or::create(builder, location, i64,
                                                        difference);
            changed =
                arith::OrIOp::create(builder, location, changed, difference);
          }
          // The first comparison has no copy to compare with: it counts as a
          // change and stores one, from which on the count is not zero.
          Value count =
              LLVM::LoadOp::create(builder, location, i64, repeats, 8);
          Value first = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::eq, count, constant(0));
          Value restart = arith::OrIOp::create(builder, location, first,
                                               isNot(changed, constant(0)));
          Value more =
              arith::AddIOp::create(builder, location, count, constant(1));
          count = arith::SelectOp::create(builder, location, restart,
                                          constant(1), more);
          LLVM::StoreOp::create(builder, location, count, repeats, 8);
          Block *drop = newBlock(), *run = newBlock();
          cf::CondBranchOp::create(
              builder, location,
              arith::CmpIOp::create(builder, location,
                                    arith::CmpIPredicate::ugt, count,
                                    constant(4)),
              drop, ValueRange{}, run, ValueRange{});
          builder.setInsertionPointToStart(drop);
          clearIngressMask(APInt::getOneBitSet(ownerCount, record.bit));
          cf::BranchOp::create(builder, location, loop);
          builder.setInsertionPointToStart(run);
        }
        emitOwnerExecution(owner, record, targets);
      }
      builder.setInsertionPointToStart(select);
      LLVM::SwitchOp::create(
          builder, location, select->getArgument(0), settled, ValueRange{},
          cases, destinations,
          SmallVector<ValueRange>(cases.size(), ValueRange{}),
          ArrayRef<int32_t>{});
      builder.setInsertionPointToStart(settled);
    }
    if (copies) {
      auto type = LLVM::LLVMArrayType::get(builder.getI8Type(), copyBytes);
      copies.setGlobalType(type);
      OpBuilder::InsertionGuard guard(builder);
      builder.createBlock(&copies.getInitializerRegion());
      Value zero = LLVM::ZeroOp::create(builder, location, type);
      LLVM::ReturnOp::create(builder, location, zero);
    }
    cf::BranchOp::create(
        builder, location, leave,
        ValueRange{llvmConstant(builder, location, i32, TALOS_RT_OK)});
    builder.setInsertionPointToStart(stopSettling);
    if (stopSettling->hasNoPredecessors())
      stopSettling->erase();
    else
      cf::BranchOp::create(builder, location, leave,
                           ValueRange{llvmConstant(builder, location, i32,
                                                   TALOS_RT_TIER_UNAVAILABLE)});
    builder.setInsertionPointToStart(leave);
    Value status =
        LLVM::ZExtOp::create(builder, location, i64, leave->getArgument(0));
    Value ran = LLVM::LoadOp::create(builder, location, i1, fallback, 1);
    ran = LLVM::ZExtOp::create(builder, location, i64, ran);
    ran = arith::ShLIOp::create(builder, location, ran, constant(32));
    LLVM::ReturnOp::create(
        builder, location,
        arith::OrIOp::create(builder, location, status, ran).getResult());
  };
  if (settles)
    emitSettle();

  if (revocable)
    emitOwnerRevocationTable(
        module, builder, location, plan,
        [&] {
          // The units whose code consults each owner's revoked bit: the unit
          // that dispatches it, and every unit whose members test it as a
          // superseding parent (emitOwnerExecution).
          auto unitOf = [&](uint32_t bit) {
            return swept(bit) ? bit / 64 : switchUnit;
          };
          SmallVector<SmallVector<uint32_t, 2>> units(mergedFragments.size());
          for (auto [recordIndex, record] : llvm::enumerate(mergedFragments)) {
            units[recordIndex].push_back(unitOf(record.bit));
            if (readyLayout.hasSummaries())
              for (unsigned parent : supersedingRecords[record.bit])
                units[parent].push_back(unitOf(record.bit));
          }
          for (auto &owner : units) {
            llvm::sort(owner);
            owner.erase(std::unique(owner.begin(), owner.end()), owner.end());
          }
          return units;
        }(),
        switchUnit + 1);

  // Wakes of NBA updates performed early (see evalNBAHeldWakesName) join the
  // ingress set once the updates of their NBA region are complete (IEEE
  // 1800-2023 4.5, 4.6(b), 4.7): after the commit, or at quiescence when the
  // region staged nothing. Designs without held publications keep their
  // coordinator IR unchanged.
  bool holdsWakes = false;
  if (auto held = module.lookupSymbol<LLVM::GlobalOp>(evalNBAHeldWakesName))
    holdsWakes =
        ::talos::schedule::has<::talos::schedule::Field::EvalNbaHeldWords>(
            held);
  auto emitHeldMerge = [&](Block *merged, ValueRange mergedOperands,
                           Block *none, ValueRange noneOperands) {
    emitNBAHeldWakeMerge(builder, location, module, merged, mergedOperands,
                         none, noneOperands);
  };
  // Every return hands the held wakes back as ordinary ingress first (see
  // releaseNBAHeldWakesBeforeReturns): a return before the region's updates
  // are complete (a runtime cut, a priority-signal checkpoint, a stop or a
  // failure) then runs them as Active events, as without holding, which the
  // direct-store proofs already admit.
  auto emitReturns = [&] {
    builder.setInsertionPointToStart(complete);
    LLVM::ReturnOp::create(builder, location, complete->getArgument(0));
    builder.setInsertionPointToStart(stopped);
    LLVM::ReturnOp::create(
        builder, location,
        llvmConstant(builder, location, i32, TALOS_RT_TIER_UNAVAILABLE));
    builder.setInsertionPointToStart(failed);
    LLVM::ReturnOp::create(builder, location, failed->getArgument(0));
    releaseNBAHeldWakesBeforeReturns(fastCoordinator);
  };

  builder.setInsertionPointToStart(commit);
  if (::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module)) {
    // Keep the eval continuation active across NBA. The common loop drains
    // runtime Active/Inactive work at the cut, then completes the remaining
    // NBA queues before any generated or runtime Active reader can resume.
    // IEEE 1800-2023 4.4.2.3-4.4.2.4 requires Inactive to settle before NBA;
    // 4.5 permits new Active evaluation only after the whole NBA event batch.
    // The captured prefix retains 4.6(b) assignment order and 4.9.4/10.4.2
    // enqueue-time RHS/target values; runtime cuts never reevaluate them.
    declareNativeRuntime(module, NativeRuntimeEntry::SchedulerPrepareEvalNba);
    declareNativeRuntime(module, NativeRuntimeEntry::SchedulerCompleteEvalNba);
    Value region = entryAlloca(builder, location, i32, 1, 4);
    // The shared commit consumes both modes' captures, including any
    // residual roots outside the generated batch. A quiet owner can add
    // only generated ingress and immediate NBA captures (4.5, 4.9.4).
    if (quietEdges) {
      auto *local = new Block, *shared = new Block;
      fastCoordinator.getBody().push_back(local);
      fastCoordinator.getBody().push_back(shared);
      cf::CondBranchOp::create(builder, location, fastEntry->getArgument(2),
                               local, shared);
      builder.setInsertionPointToStart(local);
      Value zero = llvmConstant(builder, location, i32, TALOS_RT_OK);
      if (nbaTaintWordCount) {
        Value dirty = loadNBAIndex(builder, location,
                                   schedule::NBAIndex::DirtySummary, 0);
        Value clear = llvmConstant(builder, location, i64, 0);
        Value any = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, dirty, clear);
        Value nba = llvmConstant(builder, location, i32, TALOS_RT_REGION_NBA);
        LLVM::StoreOp::create(builder, location, nba, region, 4);
        cf::CondBranchOp::create(builder, location, any, performCommit,
                                 ValueRange{}, complete, ValueRange{zero});
      } else {
        cf::BranchOp::create(builder, location, complete, ValueRange{zero});
      }
      builder.setInsertionPointToStart(shared);
    }
    Value prepareStatus =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeSymbol(NativeRuntimeEntry::SchedulerPrepareEvalNba),
            ValueRange{fastEntry->getArgument(1), region})
            .getResult();
    Block *prepared = new Block, *commitPrefix = new Block;
    fastCoordinator.getBody().push_back(prepared);
    fastCoordinator.getBody().push_back(commitPrefix);
    Value prepareOK = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, prepareStatus,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    cf::CondBranchOp::create(builder, location, prepareOK, prepared,
                             ValueRange{}, failed, ValueRange{prepareStatus});
    builder.setInsertionPointToStart(prepared);
    // The cut ran a $finish and the final procedures (IEEE 1800-2023 9.2.3):
    // dispatch no further owner and commit nothing of this slot.
    Value cutRegion = LLVM::LoadOp::create(builder, location, i32, region, 4);
    Value terminatedAtCut = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, cutRegion,
        llvmConstant(builder, location, i32, TALOS_RT_EVAL_NBA_TERMINATED));
    Block *running = new Block;
    fastCoordinator.getBody().push_back(running);
    cf::CondBranchOp::create(
        builder, location, terminatedAtCut, complete,
        ValueRange{llvmConstant(builder, location, i32, TALOS_RT_OK)}, running,
        ValueRange{});
    builder.setInsertionPointToStart(running);
    Value ingress = sweep ? activeDirty()
                          : maskedReadyWords(builder, location, ingressSet,
                                             allOwners & ~deferredOwnerMask);
    Value hasIngress = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, ingress,
        llvmConstant(builder, location, ingress.getType(), 0));
    Block *quiescent = performCommit;
    if (hasDeferred) {
      // Execute the lowest pending deferred owner, then settle what it
      // wakes before taking the cut again (IEEE 1800-2023 4.5).
      quiescent = new Block;
      fastCoordinator.getBody().push_back(quiescent);
    }
    cf::CondBranchOp::create(builder, location, hasIngress, dispatch,
                             ValueRange{}, quiescent, ValueRange{});
    if (hasDeferred) {
      // The cut just above reported any finish, and nothing has run since.
      builder.setInsertionPointToStart(quiescent);
      for (unsigned word = plan.firstDeferredBit / 64;
           word * 64 < mergedFragments.size(); ++word) {
        Value pending = arith::AndIOp::create(
            builder, location,
            loadReadyWord(builder, location, ingressSet, word),
            llvmConstant(builder, location, i64,
                         ownerMaskWord(deferredOwnerMask, word)));
        Value found = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, pending,
            llvmConstant(builder, location, i64, 0));
        Block *execute = new Block, *next = new Block;
        fastCoordinator.getBody().push_back(execute);
        fastCoordinator.getBody().push_back(next);
        cf::CondBranchOp::create(builder, location, found, execute,
                                 ValueRange{}, next, ValueRange{});
        builder.setInsertionPointToStart(execute);
        Value owner = arith::AddIOp::create(
            builder, location,
            LLVM::CountTrailingZerosOp::create(builder, location, i64, pending,
                                               true),
            llvmConstant(builder, location, i64, uint64_t{word} * 64));
        cf::BranchOp::create(builder, location, switchBlock, ValueRange{owner});
        builder.setInsertionPointToStart(next);
      }
      cf::BranchOp::create(builder, location, performCommit);
    }
    builder.setInsertionPointToStart(performCommit);
    auto barrier = LLVM::LoadOp::create(builder, location, i32, region, 4);
    if (hasDeferred)
      ::talos::schedule::set<::talos::schedule::Field::EvalNbaBarrierRead>(
          barrier, builder.getUnitAttr());
    Value isNBA = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, barrier,
        llvmConstant(builder, location, i32, TALOS_RT_REGION_NBA));
    if (!holdsWakes) {
      cf::CondBranchOp::create(
          builder, location, isNBA, commitPrefix, ValueRange{}, complete,
          ValueRange{llvmConstant(builder, location, i32, TALOS_RT_OK)});
    } else {
      Block *noCommit = new Block;
      fastCoordinator.getBody().push_back(noCommit);
      cf::CondBranchOp::create(builder, location, isNBA, commitPrefix,
                               ValueRange{}, noCommit, ValueRange{});
      // No NBA barrier: the generated region staged nothing, so its early
      // updates are complete and their wakes run now.
      builder.setInsertionPointToStart(noCommit);
      emitHeldMerge(dispatch, ValueRange{}, complete,
                    llvmConstant(builder, location, i32, TALOS_RT_OK));
    }
    builder.setInsertionPointToStart(commitPrefix);
    LLVM::StoreOp::create(builder, location,
                          llvmConstant(builder, location, i32, 0), changed, 4);
    Value prefixStatus =
        LLVM::CallOp::create(builder, location, TypeRange{i32},
                             "__talos_aot_runtime_nba_commit_v1",
                             ValueRange{fastEntry->getArgument(0),
                                        fastEntry->getArgument(1), barrier,
                                        changed})
            .getResult();
    Value prefixOK = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, prefixStatus,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    cf::CondBranchOp::create(builder, location, prefixOK, afterCommit,
                             ValueRange{}, failed, ValueRange{prefixStatus});
    builder.setInsertionPointToStart(afterCommit);
    if (quietEdges) {
      auto *shared = new Block;
      fastCoordinator.getBody().push_back(shared);
      cf::CondBranchOp::create(builder, location, fastEntry->getArgument(2),
                               dispatch, shared);
      builder.setInsertionPointToStart(shared);
    }
    if (native::has<native::CheckWakeups>(module)) {
      declareNativeRuntime(module, NativeRuntimeEntry::ContextNoteNbaEnd);
      LLVM::CallOp::create(
          builder, location, TypeRange{},
          getNativeRuntimeSymbol(NativeRuntimeEntry::ContextNoteNbaEnd),
          ValueRange{fastEntry->getArgument(1), barrier});
    }
    Value status =
        LLVM::CallOp::create(builder, location, TypeRange{i32},
                             getNativeRuntimeSymbol(
                                 NativeRuntimeEntry::SchedulerCompleteEvalNba),
                             ValueRange{fastEntry->getArgument(1), barrier,
                                        LLVM::LoadOp::create(builder, location,
                                                             i32, changed, 4)})
            .getResult();
    Value ok = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, status,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    if (!holdsWakes) {
      cf::CondBranchOp::create(builder, location, ok, dispatch, ValueRange{},
                               failed, ValueRange{status});
    } else {
      Block *committed = new Block;
      fastCoordinator.getBody().push_back(committed);
      cf::CondBranchOp::create(builder, location, ok, committed, ValueRange{},
                               failed, ValueRange{status});
      builder.setInsertionPointToStart(committed);
      emitHeldMerge(dispatch, ValueRange{}, dispatch, ValueRange{});
    }
    emitReturns();
    return success();
  }
  // NBA fanout often needs a blocking-only settle iteration. At quiescence,
  // skip the entire commit/probe path if that iteration staged no new NBA.
  // Dynamic slots do not set fixed-root dirty bits, so both representations
  // must be empty. This does not clear any four-state/promotion evidence.
  Value pendingNBA = llvmConstant(builder, location, i64, 0);
  if (nbaTaintWordCount != 0) {
    for (uint32_t word = 0; word != nbaTaintWordCount; ++word) {
      Value dirty =
          loadNBAIndex(builder, location, schedule::NBAIndex::DirtyRoots, word);
      pendingNBA = arith::OrIOp::create(builder, location, pendingNBA, dirty);
    }
  }
  // One summary word covers every fixed dynamic slot: this test runs at each
  // quiescent point, so its cost must not grow with the number of slots.
  if (plan.hasDynamicNBASlots) {
    Value pending = LLVM::LoadOp::create(
        builder, location, i32,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalDynamicNBAPendingName),
        4);
    pendingNBA = arith::OrIOp::create(
        builder, location, pendingNBA,
        arith::ExtUIOp::create(builder, location, i64, pending));
  }
  if (plan.hasOrderedNBA)
    pendingNBA = arith::OrIOp::create(
        builder, location, pendingNBA,
        arith::ExtUIOp::create(builder, location, i64,
                               evalNBAQueueSize(builder, location)));
  Value noNBA = arith::CmpIOp::create(builder, location,
                                      arith::CmpIPredicate::eq, pendingNBA,
                                      llvmConstant(builder, location, i64, 0));
  if (!holdsWakes) {
    cf::CondBranchOp::create(
        builder, location, noNBA, complete,
        ValueRange{llvmConstant(builder, location, i32, TALOS_RT_OK)},
        performCommit, ValueRange{});
  } else {
    // Nothing generated is staged: the generated part of the region was
    // performed early, and its wakes run now. Runtime-owned NBAs may still be
    // pending; running these wakes before them is the behavior without
    // holding, which the direct-store proofs admit. Otherwise the wakes wait
    // for the commit.
    Block *noStaged = new Block;
    fastCoordinator.getBody().push_back(noStaged);
    cf::CondBranchOp::create(builder, location, noNBA, noStaged, ValueRange{},
                             performCommit, ValueRange{});
    builder.setInsertionPointToStart(noStaged);
    emitHeldMerge(dispatch, ValueRange{}, complete,
                  llvmConstant(builder, location, i32, TALOS_RT_OK));
  }

  builder.setInsertionPointToStart(performCommit);
  // IEEE 1800-2023 38.36.1, 10.4.2: a VPI value-change watch first registered
  // beneath this coordinator call, after its owners staged NBA updates of the
  // watched root, receives each change those updates make when they commit.
  // The runtime then answers the NBA cut with TALOS_RT_RUNTIME_WORK_PUBLISH,
  // and the staging commits through the publishing barrier, which captures
  // after each assignment. So does a wait of the runtime that began there
  // (9.4.2). HDL fanout is that of the four-state barrier.
  // Placed after the blocks of the commit, which runs in every slot.
  Block *publishCommit = plan.publishingNBACommit ? new Block : nullptr;
  {
    Block *commitBody = new Block;
    fastCoordinator.getBody().push_back(commitBody);
    emitRuntimeCut(TALOS_RT_REGION_OBSERVED, TALOS_RT_RUNTIME_YIELD_STAGED,
                   commitBody, ValueRange{}, publishCommit);
    // The commit below continues in commitBody.
    builder.setInsertionPointToStart(commitBody);
  }
  {
    // A path dispatcher can reject after coordinator entry.  Observe that
    // rejection at the barrier so its four-state staging is never committed
    // by the compact value-plane-only path.
    Value dispatcherFallbackFlag = LLVM::LoadOp::create(
        builder, location, builder.getI8Type(),
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalStepFourStateFallbackName),
        1);
    Value dispatcherFallback = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, dispatcherFallbackFlag,
        llvmConstant(builder, location, builder.getI8Type(), 0));
    Value priorFallback = LLVM::LoadOp::create(
        builder, location, builder.getI1Type(), fourStateFallback, 1);
    LLVM::StoreOp::create(builder, location,
                          arith::OrIOp::create(builder, location, priorFallback,
                                               dispatcherFallback),
                          fourStateFallback, 1);
  }
  LLVM::StoreOp::create(builder, location,
                        llvmConstant(builder, location, i32, 0), changed, 4);
  Value commitStatus;
  {
    Block *fastTwoStateCommit = new Block;
    Block *canonicalTwoStateCommit = new Block;
    Block *fourStateCommit = new Block;
    Block *checkFallbackNBA = new Block;
    Block *checkCanonicalNBA = new Block;
    Block *selectFastNBA = new Block;
    Block *latchFastNBA = new Block;
    Block *commitJoin = new Block;
    commitJoin->addArgument(i32, location);
    fastCoordinator.getBody().push_back(checkFallbackNBA);
    fastCoordinator.getBody().push_back(checkCanonicalNBA);
    fastCoordinator.getBody().push_back(selectFastNBA);
    fastCoordinator.getBody().push_back(latchFastNBA);
    fastCoordinator.getBody().push_back(fastTwoStateCommit);
    fastCoordinator.getBody().push_back(canonicalTwoStateCommit);
    fastCoordinator.getBody().push_back(fourStateCommit);
    fastCoordinator.getBody().push_back(commitJoin);
    // Each NBA barrier calls the variant of its value domain; the variants
    // are declared here and defined from their source once it is complete.
    auto barrierVariant = [&](StringRef name, Type result) {
      getOrDeclareGeneratedFunction(module, name, result,
                                    {pointer, pointer, i32, pointer});
      return SymbolRefAttr::get(context, name);
    };
    if (publishCommit) {
      OpBuilder::InsertionGuard guard(builder);
      fastCoordinator.getBody().push_back(publishCommit);
      builder.setInsertionPointToStart(publishCommit);
      // As the commit below: this step's dispatcher fallback joins the
      // call's four-state evidence, and the barrier reports its changes.
      Value flag = LLVM::LoadOp::create(
          builder, location, builder.getI8Type(),
          LLVM::AddressOfOp::create(builder, location, pointer,
                                    evalStepFourStateFallbackName),
          1);
      Value prior = LLVM::LoadOp::create(builder, location,
                                         builder.getI1Type(), fourStateFallback,
                                         1);
      LLVM::StoreOp::create(
          builder, location,
          arith::OrIOp::create(
              builder, location, prior,
              arith::CmpIOp::create(
                  builder, location, arith::CmpIPredicate::ne, flag,
                  llvmConstant(builder, location, builder.getI8Type(), 0))),
          fourStateFallback, 1);
      LLVM::StoreOp::create(builder, location,
                            llvmConstant(builder, location, i32, 0), changed,
                            4);
      // The four-state barrier is exact for every staging; its copy adds
      // only the captures.
      FlatSymbolRefAttr publishing =
          barrierVariant(staticNBACommitPublishingName, i32);
      Value region =
          llvmConstant(builder, location, i32, TALOS_RT_REGION_NBA);
      Value status = LLVM::CallOp::create(
                         builder, location, TypeRange{i32}, publishing,
                         ValueRange{fastEntry->getArgument(0),
                                    fastEntry->getArgument(1), region, changed})
                         .getResult();
      // Fixed roots commit without record boundaries: capture once more
      // after a complete barrier, and fail the commit as it would.
      auto *captureLast = new Block;
      fastCoordinator.getBody().push_back(captureLast);
      cf::CondBranchOp::create(
          builder, location,
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                status,
                                llvmConstant(builder, location, i32,
                                             TALOS_RT_OK)),
          captureLast, ValueRange{}, commitJoin, ValueRange{status});
      builder.setInsertionPointToStart(captureLast);
      Value captured = emitNBACommitCapture(
          builder, location, module, fastEntry->getArgument(1),
          plan.publishesToVPI, /*last=*/true);
      cf::BranchOp::create(builder, location, commitJoin, ValueRange{captured});
    }
    auto tryStaticPublication = [&](StringRef variant) {
      FlatSymbolRefAttr callee = barrierVariant(variant, builder.getI1Type());
      Value region = llvmConstant(builder, location, i32, TALOS_RT_REGION_NBA);
      auto attempt = LLVM::CallOp::create(
          builder, location, TypeRange{builder.getI1Type()}, callee,
          ValueRange{fastEntry->getArgument(0), fastEntry->getArgument(1),
                     region, changed});
      auto *fallback = new Block;
      fastCoordinator.getBody().push_back(fallback);
      cf::CondBranchOp::create(
          builder, location, attempt.getResult(), commitJoin,
          ValueRange{llvmConstant(builder, location, i32, TALOS_RT_OK)},
          fallback, ValueRange{});
      builder.setInsertionPointToStart(fallback);
    };
    Value usedFallback = LLVM::LoadOp::create(
        builder, location, builder.getI1Type(), fourStateFallback, 1);
    // In the promoted clock loop, rechecking a four-state payload is
    // exceptional. Keep that work off the path to the certified commit.
    markLikelyFalse(cf::CondBranchOp::create(
        builder, location, usedFallback, checkFallbackNBA, ValueRange{},
        selectFastNBA, ValueRange{}));
    auto markCurrentDirtyRootsFast = [&] {
      for (uint32_t word = 0; word != nbaTaintWordCount; ++word) {
        Value dirty = loadNBAIndex(builder, location,
                                   schedule::NBAIndex::DirtyRoots, word);
        Value fastRoots = loadMaskWord(builder, location,
                                       schedule::EvalMask::FastNBARoots, word);
        storeMaskWord(builder, location,
                      arith::OrIOp::create(builder, location, fastRoots, dirty),
                      schedule::EvalMask::FastNBARoots, word);
      }
    };
    builder.setInsertionPointToStart(selectFastNBA);
    Value fastRootsKnown =
        llvmConstant(builder, location, builder.getI1Type(), 0);
    if (nbaTaintWordCount != 0) {
      Value missingFastRoot =
          llvmConstant(builder, location, builder.getI1Type(), 0);
      for (uint32_t word = 0; word != nbaTaintWordCount; ++word) {
        Value dirty = loadNBAIndex(builder, location,
                                   schedule::NBAIndex::DirtyRoots, word);
        Value fastRoots = loadMaskWord(builder, location,
                                       schedule::EvalMask::FastNBARoots, word);
        Value missing = arith::AndIOp::create(
            builder, location, dirty,
            arith::XOrIOp::create(
                builder, location, fastRoots,
                llvmConstant(builder, location, i64, UINT64_MAX)));
        missingFastRoot = arith::OrIOp::create(
            builder, location, missingFastRoot,
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  missing,
                                  llvmConstant(builder, location, i64, 0)));
      }
      fastRootsKnown = arith::OrIOp::create(
          builder, location, fastRootsKnown,
          arith::XOrIOp::create(
              builder, location, missingFastRoot,
              llvmConstant(builder, location, builder.getI1Type(), 1)));
    }
    // Known destination certificates persist across ordinary clocks. Keep
    // the value-only barrier on the hot path; X/Z recovery remains cold.
    markLikelyTrue(cf::CondBranchOp::create(
        builder, location, fastRootsKnown, fastTwoStateCommit, ValueRange{},
        checkCanonicalNBA, ValueRange{}));
    builder.setInsertionPointToStart(checkFallbackNBA);
    // A four-state owner may stage only known values. If its dirty roots have
    // zero canonical and staged unknown bits, rejoin the ordinary handoff:
    // canonicalize all dirty roots once if needed, latch the compact barrier
    // at that quiescent boundary, and keep it selected on later clocks. This
    // prevents an X-valued monitor closure from downgrading unrelated DUT
    // registers forever while retaining the four-state barrier for a
    // genuinely unknown write.
    Value fallbackNBAKnown =
        LLVM::CallOp::create(
            builder, location, TypeRange{builder.getI1Type()},
            SymbolRefAttr::get(context, nbaKnownName),
            ValueRange{
                llvmConstant(builder, location, i32, TALOS_RT_REGION_NBA),
                llvmConstant(builder, location, builder.getI1Type(), 1),
                llvmConstant(builder, location, builder.getI1Type(), 1)})
            .getResult();
    cf::CondBranchOp::create(builder, location, fallbackNBAKnown, selectFastNBA,
                             ValueRange{}, fourStateCommit, ValueRange{});
    builder.setInsertionPointToStart(checkCanonicalNBA);
    Value canonicalNBAKnown =
        LLVM::CallOp::create(
            builder, location, TypeRange{builder.getI1Type()},
            SymbolRefAttr::get(context, nbaKnownName),
            ValueRange{
                llvmConstant(builder, location, i32, TALOS_RT_REGION_NBA),
                llvmConstant(builder, location, builder.getI1Type(), 1),
                llvmConstant(builder, location, builder.getI1Type(), 0)})
            .getResult();
    markLikelyTrue(cf::CondBranchOp::create(
        builder, location, canonicalNBAKnown, latchFastNBA, ValueRange{},
        canonicalTwoStateCommit, ValueRange{}));
    builder.setInsertionPointToStart(latchFastNBA);
    markCurrentDirtyRootsFast();
    cf::BranchOp::create(builder, location, fastTwoStateCommit);
    builder.setInsertionPointToStart(fastTwoStateCommit);
    tryStaticPublication(staticNBAPublicationFastName);
    auto fastTwoStateCall = LLVM::CallOp::create(
        builder, location, TypeRange{i32},
        barrierVariant(staticNBACommitFastName, i32),
        ValueRange{fastEntry->getArgument(0), fastEntry->getArgument(1),
                   llvmConstant(builder, location, i32, TALOS_RT_REGION_NBA),
                   changed});
    cf::BranchOp::create(builder, location, commitJoin,
                         ValueRange{fastTwoStateCall.getResult()});
    builder.setInsertionPointToStart(canonicalTwoStateCommit);
    // Clearing the current mask can leave X/Z elsewhere in a partial root.
    // Only the whole-root knownness query above may latch its certificate.
    tryStaticPublication(staticNBAPublicationTwoStateName);
    auto canonicalTwoStateCall = LLVM::CallOp::create(
        builder, location, TypeRange{i32},
        barrierVariant(staticNBACommitTwoStateName, i32),
        ValueRange{fastEntry->getArgument(0), fastEntry->getArgument(1),
                   llvmConstant(builder, location, i32, TALOS_RT_REGION_NBA),
                   changed});
    cf::BranchOp::create(builder, location, commitJoin,
                         ValueRange{canonicalTwoStateCall.getResult()});
    builder.setInsertionPointToStart(fourStateCommit);
    tryStaticPublication(staticNBAPublicationName);
    Value fourStateStatus =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            SymbolRefAttr::get(context, evalFourStateNBAHandoffName),
            ValueRange{fastEntry->getArgument(0), fastEntry->getArgument(1),
                       changed})
            .getResult();
    cf::BranchOp::create(builder, location, commitJoin,
                         ValueRange{fourStateStatus});
    builder.setInsertionPointToStart(commitJoin);
    commitStatus = commitJoin->getArgument(0);
  }
  Value commitOK = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::eq, commitStatus,
      llvmConstant(builder, location, i32, TALOS_RT_OK));
  cf::CondBranchOp::create(builder, location, commitOK, afterCommit,
                           ValueRange{}, failed, ValueRange{commitStatus});

  builder.setInsertionPointToStart(afterCommit);
  if (holdsWakes) {
    Block *merged = new Block;
    fastCoordinator.getBody().push_back(merged);
    emitHeldMerge(merged, ValueRange{}, merged, ValueRange{});
    builder.setInsertionPointToStart(merged);
  }
  Value postNBAReady;
  if (sweep) {
    Value dirty = activeDirty();
    postNBAReady = arith::OrIOp::create(
        builder, location, dirty,
        maskedReadyWords(builder, location, ingressSet, deferredOwnerMask));
  } else {
    postNBAReady = combinedIngress();
  }
  Value postNBAEmpty = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::eq, postNBAReady,
      llvmConstant(builder, location, i64, 0));
  cf::CondBranchOp::create(builder, location, postNBAEmpty, complete,
                           ValueRange{commitStatus}, dispatch, ValueRange{});
  emitReturns();
  return success();
}

} // namespace talos::detail
