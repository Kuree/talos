//===- MaterializeClockedControl.cpp - Explicit clock-control state
//--------===//

#include "talos/Conversion/Passes.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_TALOSSIMMATERIALIZECLOCKEDCONTROLPASS
#include "talos/Conversion/Passes.h.inc"

namespace {
class TalosSimMaterializeClockedControlPass final
    : public impl::TalosSimMaterializeClockedControlPassBase<
          TalosSimMaterializeClockedControlPass> {
  void runOnOperation() override;
};

void TalosSimMaterializeClockedControlPass::runOnOperation() {
  sim::SimDesignOp design = getOperation();
  // This executable rewrite must precede persistent graph construction.
  if (design.getComputeGraphAttr())
    return;
  DenseMap<StringAttr, SmallVector<sim::SimSpawnOp>> spawns;
  design.walk([&](sim::SimSpawnOp spawn) {
    spawns[spawn.getCalleeAttr().getAttr()].push_back(spawn);
  });
  uint64_t nextStorage = 0;
  for (auto declaration :
       design.getBody().front().getOps<sim::SimStorageDeclOp>())
    nextStorage = std::max(nextStorage, declaration.getId() + 1);
  DenseMap<uint64_t, uint64_t> codeUnitScopes;
  for (auto declaration :
       design.getBody().front().getOps<sim::SimCodeUnitDeclOp>())
    codeUnitScopes[declaration.getId()] = declaration.getScopeId();
  // The scope for state private to one process instance. The process needs
  // one unconditional root spawn with no externally observable process
  // handle: a shared slot is not valid for reentrant or dynamically spawned
  // code. Its entry block receives the context that addresses the slot.
  auto singletonScope =
      [&](sim::SimFuncOp function) -> std::optional<uint64_t> {
    if (function.isExternal())
      return std::nullopt;
    auto found = spawns.find(function.getSymNameAttr());
    if (found == spawns.end() || found->second.size() != 1)
      return std::nullopt;
    sim::SimSpawnOp spawn = found->second.front();
    auto parent = spawn->getParentOfType<sim::SimFuncOp>();
    if (!parent || parent.getEntryKind() != sim::EntryKind::RootInitializer ||
        spawn->getBlock() != &parent.getBody().front() ||
        !spawn.getResult().use_empty())
      return std::nullopt;
    Block &entry = function.getBody().front();
    if (entry.getNumArguments() == 0 ||
        !isa<sim::ContextType>(entry.getArgument(0).getType()))
      return std::nullopt;
    std::optional<uint64_t> codeUnit = function.getCodeUnitId();
    if (!codeUnit)
      return std::nullopt;
    auto scope = codeUnitScopes.find(*codeUnit);
    if (scope == codeUnitScopes.end())
      return std::nullopt;
    return scope->second;
  };

  for (auto function : design.getBody().front().getOps<sim::SimFuncOp>()) {
    if (function.isExternal() ||
        (function.getEntryKind() != sim::EntryKind::Initial &&
         !::talos::schedule::has<schedule::metadata::periodicControl>(
             function)) ||
        ::talos::schedule::has<schedule::metadata::clockedControl>(function))
      continue;
    std::optional<uint64_t> scope = singletonScope(function);
    if (!scope)
      continue;
    Block &entry = function.getBody().front();
    SmallVector<sim::SimSuspendEdgeOp> waits;
    bool supported = true;
    function.walk([&](Operation *operation) {
      if (!sim::isSuspensionOp(operation))
        return;
      auto wait = dyn_cast<sim::SimSuspendEdgeOp>(operation);
      if (!wait || operation->getParentRegion() != &function.getBody() ||
          wait.getResumeRegionAttr()) {
        supported = false;
        return;
      }
      waits.push_back(wait);
    });
    if (!supported || waits.empty())
      continue;
    auto watched = dyn_cast<BlockArgument>(waits.front().getWatched());
    if (!watched || watched.getOwner() != &entry)
      continue;
    llvm::DenseSet<Block *> destinations;
    bool hasState = waits.size() > 1;
    for (auto wait : waits) {
      Block *resume = wait.getContinuation();
      if (wait.getWatched() != watched ||
          wait.getEdge() != waits.front().getEdge() || !resume->hasOneUse() ||
          !destinations.insert(resume).second)
        supported = false;
      for (Value operand : wait.getContinuationOperands()) {
        auto type = dyn_cast<IntegerType>(operand.getType());
        if (!type || type.getWidth() > 64)
          supported = false;
        hasState = true;
      }
    }
    if (!supported || !hasState)
      continue;

    OpBuilder declarationBuilder(function);
    auto makeSlot = [&](Type type) -> uint64_t {
      uint64_t id = nextStorage++;
      auto slotDeclaration = sim::SimStorageDeclOp::create(
          declarationBuilder, function.getLoc(), id, *scope, type,
          sim::Lifetime::Design, StringAttr{}, StringAttr{},
          schedule::ComputeObservabilityKindAttr::get(
              design.getContext(),
              schedule::ComputeObservabilityKind::Invisible),
          sim::VPITypeSemanticsAttr{});
      sim::set<sim::metadata::InternalState>(
          slotDeclaration, declarationBuilder.getUnitAttr());
      return id;
    };
    // Rematerialize immutable handles at each access rather than threading
    // them through the wait as new coroutine-frame arguments.
    auto reference = [&](OpBuilder &builder, Location loc, uint64_t id,
                         Type type) -> Value {
      return sim::SimContextStorageOp::create(
          builder, loc, sim::RefType::get(design.getContext(), type),
          entry.getArgument(0), id);
    };
    Type phaseType = declarationBuilder.getI32Type();
    uint64_t phase = makeSlot(phaseType);
    // Zero is retired. Preserve termination on fallback, and make later native
    // clock activations inert without replaying terminal side effects.
    SmallVector<sim::SimReturnOp> returns;
    function.walk([&](sim::SimReturnOp op) { returns.push_back(op); });
    for (auto op : returns) {
      OpBuilder builder(op);
      Value zero = arith::ConstantIntOp::create(builder, op.getLoc(), 0, 32);
      sim::SimRefStoreOp::create(
          builder, op.getLoc(), zero,
          reference(builder, op.getLoc(), phase, phaseType));
    }

    auto *commonWait = new Block;
    auto *dispatch = new Block;
    auto *retired = new Block;
    function.getBody().push_back(commonWait);
    function.getBody().push_back(dispatch);
    function.getBody().push_back(retired);
    OpBuilder builder = OpBuilder::atBlockEnd(commonWait);
    auto merged = sim::SimSuspendEdgeOp::create(
        builder, waits.front().getLoc(), waits.front().getEdge(), watched,
        ValueRange{}, waits.front().getSiteAttr(), sim::EventRegionAttr{},
        dispatch);
    if (::talos::schedule::has<schedule::metadata::proceduralEventWait>(
            waits.front()))
      ::talos::schedule::set<schedule::metadata::proceduralEventWait>(
          merged, builder.getUnitAttr());
    builder.setInsertionPointToEnd(retired);
    sim::SimReturnOp::create(builder, function.getLoc(), ValueRange{});

    for (auto [index, wait] : llvm::enumerate(waits)) {
      auto *resume = new Block;
      auto *next = index + 1 == waits.size() ? retired : new Block;
      function.getBody().push_back(resume);
      if (next != retired)
        function.getBody().push_back(next);
      OpBuilder atWait(wait);
      OpBuilder atResume = OpBuilder::atBlockEnd(resume);
      SmallVector<Value> operands;
      for (Value operand : wait.getContinuationOperands()) {
        uint64_t slot = makeSlot(operand.getType());
        sim::SimRefStoreOp::create(
            atWait, wait.getLoc(), operand,
            reference(atWait, wait.getLoc(), slot, operand.getType()));
        operands.push_back(sim::SimRefLoadOp::create(
            atResume, wait.getLoc(), operand.getType(),
            reference(atResume, wait.getLoc(), slot, operand.getType())));
      }
      Value phaseValue =
          arith::ConstantIntOp::create(atWait, wait.getLoc(), index + 1, 32);
      sim::SimRefStoreOp::create(
          atWait, wait.getLoc(), phaseValue,
          reference(atWait, wait.getLoc(), phase, phaseType));
      cf::BranchOp::create(atWait, wait.getLoc(), commonWait);
      cf::BranchOp::create(atResume, wait.getLoc(), wait.getContinuation(),
                           operands);
      builder.setInsertionPointToEnd(dispatch);
      Value current = sim::SimRefLoadOp::create(
          builder, wait.getLoc(), phaseType,
          reference(builder, wait.getLoc(), phase, phaseType));
      Value expected =
          arith::ConstantIntOp::create(builder, wait.getLoc(), index + 1, 32);
      Value matches = arith::CmpIOp::create(
          builder, wait.getLoc(), arith::CmpIPredicate::eq, current, expected);
      cf::CondBranchOp::create(builder, wait.getLoc(), matches, resume, next);
      dispatch = next;
      wait.erase();
    }
    ::talos::schedule::set<schedule::metadata::clockedControl>(
        function, builder.getUnitAttr());
  }

  // IEEE 1800-2023 9.2.1: an initial procedure executes once, and its
  // activity ceases when its statement has finished. A native eval activation
  // runs from the procedure's wait on every change of what it waits on, also
  // before the procedure first reaches the wait and after it has finished. A
  // procedure with one signal wait that can finish therefore keeps a private
  // live bit, set before the wait and cleared where the procedure finishes.
  // Its continuation runs only while the bit is set, that is while the
  // procedure waits; otherwise it returns at once and changes nothing.
  for (auto function : design.getBody().front().getOps<sim::SimFuncOp>()) {
    if (function.isExternal() ||
        function.getEntryKind() != sim::EntryKind::Initial ||
        ::talos::schedule::has<schedule::metadata::clockedControl>(function) ||
        ::talos::schedule::has<schedule::Field::InitialLiveSlot>(function))
      continue;
    std::optional<uint64_t> scope = singletonScope(function);
    if (!scope)
      continue;
    Block &entry = function.getBody().front();
    Operation *wait = nullptr;
    unsigned suspensions = 0;
    SmallVector<sim::SimReturnOp> returns;
    function.walk([&](Operation *operation) {
      if (sim::isSuspensionOp(operation)) {
        ++suspensions;
        wait = operation;
      }
      if (auto finish = dyn_cast<sim::SimReturnOp>(operation))
        returns.push_back(finish);
    });
    // The signal waits a native eval activation can start from
    // (MaterializeComputeFusion.cpp, isEvalDirectWait).
    if (suspensions != 1 || returns.empty() ||
        !isa<sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp,
             sim::SimSuspendAnyOp, sim::SimSuspendObserveOp>(wait) ||
        wait->getParentRegion() != &function.getBody() ||
        wait->getNumSuccessors() != 1)
      continue;

    OpBuilder builder(function);
    Location location = function.getLoc();
    Type bit = builder.getI1Type();
    uint64_t live = nextStorage++;
    auto liveDeclaration = sim::SimStorageDeclOp::create(
        builder, location, live, *scope, bit, sim::Lifetime::Design,
        StringAttr{}, StringAttr{},
        schedule::ComputeObservabilityKindAttr::get(
            design.getContext(), schedule::ComputeObservabilityKind::Invisible),
        sim::VPITypeSemanticsAttr{});
    sim::set<sim::metadata::InternalState>(liveDeclaration,
                                           builder.getUnitAttr());
    auto liveReference = [&](OpBuilder &at, Location loc) -> Value {
      return sim::SimContextStorageOp::create(
          at, loc, sim::RefType::get(design.getContext(), bit),
          entry.getArgument(0), live);
    };
    auto storeLive = [&](Operation *before, bool value) {
      OpBuilder at(before);
      Value constant =
          arith::ConstantOp::create(at, before->getLoc(), at.getBoolAttr(value));
      sim::SimRefStoreOp::create(at, before->getLoc(), constant,
                                 liveReference(at, before->getLoc()));
    };
    for (sim::SimReturnOp finish : returns)
      storeLive(finish, false);
    storeLive(wait, true);
    // The wait resumes into a guard that passes the continuation operands on.
    Block *continuation = wait->getSuccessor(0);
    auto *guard = new Block;
    function.getBody().getBlocks().insert(Region::iterator(continuation),
                                          guard);
    SmallVector<Value> forwarded;
    for (BlockArgument argument : continuation->getArguments())
      forwarded.push_back(
          guard->addArgument(argument.getType(), argument.getLoc()));
    wait->setSuccessor(guard, 0);
    auto *finished = new Block;
    function.getBody().push_back(finished);
    OpBuilder guardBuilder = OpBuilder::atBlockEnd(guard);
    Value isLive = sim::SimRefLoadOp::create(
        guardBuilder, wait->getLoc(), bit,
        liveReference(guardBuilder, wait->getLoc()));
    cf::CondBranchOp::create(guardBuilder, wait->getLoc(), isLive,
                             continuation, forwarded, finished, ValueRange{});
    guardBuilder.setInsertionPointToEnd(finished);
    sim::SimReturnOp::create(guardBuilder, location, ValueRange{});
    ::talos::schedule::set<schedule::Field::InitialLiveSlot>(
        function, guardBuilder.getI64IntegerAttr(live));
  }
}
} // namespace
} // namespace talos
