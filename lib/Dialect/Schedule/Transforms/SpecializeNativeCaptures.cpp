//===- SimulationAOTPlanning.cpp - Native AOT plan derivation -----------===//

#include "../../../Conversion/SimulationToLLVMCoroutine/SimulationAOTPlanning.h"
#include "../../../Conversion/SimulationToLLVMCoroutine/SimulationToLLVMCoroutinePrivate.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/SimulationScheduleAnalysis.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/StableHandle.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"

using namespace mlir;

namespace talos::detail {
namespace {
// Only function signatures can lose symbol references during direct-call
// specialization. Cloning a context projection leaves its original symbol
// references in place.
class CaptureSymbolUses {
public:
  explicit CaptureSymbolUses(sim::SimDesignOp design) {
    auto uses = analysis::getSymbolUsesConcurrently(&design.getBody());
    if (!uses)
      return;
    for (const auto &use : *uses) {
      StringAttr name = use.getSymbolRef().getRootReference();
      Operation *user = use.getUser();
      if (isa<sim::SimFuncOp>(user)) {
        if (functionRefs[user].insert(name).second)
          ++functionUserCounts[name];
        continue;
      }
      auto [entry, first] = soleFixedUsers.try_emplace(name, user);
      if (!first)
        entry->second = nullptr;
    }
  }

  bool isOnlyUse(sim::SimFuncOp callee, sim::SimCallOp call) const {
    StringAttr name = callee.getSymNameAttr();
    return soleFixedUsers.lookup(name) == call &&
           functionUserCounts.lookup(name) == 0;
  }

  void signatureChanged(sim::SimFuncOp function) {
    auto found = functionRefs.find(function);
    if (found == functionRefs.end())
      return;
    // Erasing arguments can only remove references. Keep any that still
    // occur elsewhere in the function's own attributes or type.
    llvm::SmallDenseSet<StringAttr, 2> remaining;
    function->getAttrDictionary().walk<WalkOrder::PreOrder>(
        [&](SymbolRefAttr ref) {
          StringAttr name = ref.getRootReference();
          if (found->second.contains(name))
            remaining.insert(name);
          return WalkResult::skip();
        });
    for (StringAttr name : found->second)
      if (!remaining.contains(name))
        --functionUserCounts.at(name);
    found->second = std::move(remaining);
  }

private:
  DenseMap<StringAttr, Operation *> soleFixedUsers;
  DenseMap<StringAttr, unsigned> functionUserCounts;
  DenseMap<Operation *, llvm::SmallDenseSet<StringAttr, 2>> functionRefs;
};

/// The operations that make `value` from `context` when it names a design
/// object or a fixed part of one, such as the element of an array that a ref
/// port is connected to or the bits of a net that a modport expression names.
/// Empty for any other value.
SmallVector<Operation *, 2> getFixedCapture(Value value, Value context) {
  SmallVector<Operation *, 2> operations;
  Operation *producer = value.getDefiningOp();
  while (isa_and_nonnull<sim::SimRefSubelementOp, sim::SimRefExtractOp,
                         sim::SimNetExtractOp, sim::SimDriverSubelementOp,
                         sim::SimDriverExtractOp>(producer)) {
    operations.push_back(producer);
    producer = producer->getOperand(0).getDefiningOp();
  }
  if (!isa_and_nonnull<sim::SimContextStorageOp, sim::SimContextNetOp,
                       sim::SimContextDriverOp, sim::SimContextEventOp>(
          producer) ||
      producer->getOperand(0) != context)
    return {};
  operations.push_back(producer);
  std::reverse(operations.begin(), operations.end());
  return operations;
}

/// Make the fixed capture `argument` anew in each block of `function` that
/// uses it.
void specializeArgument(sim::SimFuncOp function, BlockArgument argument,
                        ArrayRef<Operation *> capture, Value context) {
  SmallVector<OpOperand *> uses;
  for (OpOperand &use : argument.getUses())
    uses.push_back(&use);
  DenseMap<Block *, Value> specializedByBlock;
  for (OpOperand *use : uses) {
    Block *block = use->getOwner()->getBlock();
    auto [position, inserted] = specializedByBlock.try_emplace(block, Value{});
    if (inserted) {
      OpBuilder builder(function.getContext());
      builder.setInsertionPointToStart(block);
      IRMapping mapping;
      mapping.map(context, function.getArgument(0));
      for (Operation *operation : capture)
        position->second = builder.clone(*operation, mapping)->getResult(0);
    }
    use->set(position->second);
  }
}
} // namespace

LogicalResult
specializeNativeAOTCaptures(ModuleOp module,
                            const analysis::NativeAOTAnalysis &eligibility) {
  (void)eligibility;
  sim::SimFuncOp root;
  sim::forEachDesignOp(module, [&](sim::SimFuncOp function) {
    if (function.getEntryKind() == sim::EntryKind::RootInitializer)
      root = function;
  });
  if (!root)
    return module.emitError(
        "cannot specialize AOT captures without a root initializer");
  // Capture rewriting changes operands and signatures, never symbol identity.
  // Keep lookup local to each design while sharing its index across actors.
  SymbolTableCollection symbols;

  // Capture addressing is independent of scheduler eligibility.  A callee
  // with exactly one whole-design spawn has the same fixed context object on
  // every activation even when conditional waits or control loops keep that
  // actor on the generic scheduler.  Duplicate or dynamic spawns remain on
  // ordinary frame captures.
  llvm::StringMap<unsigned> spawnCounts;
  module.walk([&](sim::SimSpawnOp spawn) { ++spawnCounts[spawn.getCallee()]; });

  WalkResult specialized = root.walk([&](sim::SimSpawnOp spawn) {
    sim::SimDesignOp design = spawn->getParentOfType<sim::SimDesignOp>();
    sim::SimFuncOp target = design ? symbols.lookupSymbolIn<sim::SimFuncOp>(
                                         design, spawn.getCalleeAttr())
                                   : nullptr;
    if (!target || spawnCounts.lookup(spawn.getCallee()) != 1)
      return WalkResult::advance();
    Block &entry = target.getBody().front();
    if (spawn.getNumOperands() != entry.getNumArguments()) {
      spawn.emitOpError("AOT capture specialization found an invalid arity");
      return WalkResult::interrupt();
    }
    if (entry.getNumArguments() == 0 ||
        !isa<sim::ContextType>(entry.getArgument(0).getType())) {
      target.emitOpError(
          "AOT capture specialization requires a context entry capture");
      return WalkResult::interrupt();
    }

    // The actor's eval body and the bodies of its handoff continuations
    // borrow the same captures.
    SmallVector<sim::SimFuncOp> evalBodies;
    SmallVector<FlatSymbolRefAttr> evalBodyRefs;
    if (auto evalBodyRef =
            ::talos::schedule::get<::talos::schedule::Field::EvalBody>(target))
      evalBodyRefs.push_back(evalBodyRef);
    if (auto handoffs =
            ::talos::schedule::get<::talos::schedule::Field::EvalHandoffBodies>(
                target))
      for (Attribute handoff : handoffs)
        evalBodyRefs.push_back(cast<FlatSymbolRefAttr>(handoff));
    for (FlatSymbolRefAttr evalBodyRef : evalBodyRefs) {
      auto evalBody =
          symbols.lookupSymbolIn<sim::SimFuncOp>(design, evalBodyRef);
      if (!evalBody || evalBody.getBody().front().getNumArguments() !=
                           entry.getNumArguments()) {
        target.emitOpError("AOT eval body has an invalid capture signature");
        return WalkResult::interrupt();
      }
      evalBodies.push_back(evalBody);
    }

    for (unsigned index = 1; index != entry.getNumArguments(); ++index) {
      Value context = spawn.getOperand(0);
      auto capture = getFixedCapture(spawn.getOperand(index), context);
      if (capture.empty())
        continue;
      // Generated bodies have no other way to know which part of the state a
      // view names. The process itself reads it through its handle, and the
      // clock plans take the part from the argument's descriptor.
      if (capture.size() == 1)
        specializeArgument(target, entry.getArgument(index), capture, context);
      for (sim::SimFuncOp evalBody : evalBodies)
        specializeArgument(evalBody, evalBody.getArgument(index), capture,
                           context);
    }
    for (sim::SimFuncOp evalBody : evalBodies) {
      // Eval bodies consume persistent captures through canonical state
      // projections after specialization. Keep the required context operand,
      // but do not carry dead actor-frame captures into the native hot ABI.
      llvm::BitVector erase(evalBody.getNumArguments());
      for (BlockArgument argument : evalBody.getArguments())
        if (argument.getArgNumber() != 0 && argument.use_empty())
          erase.set(argument.getArgNumber());
      if (erase.any() && failed(evalBody.eraseArguments(erase))) {
        evalBody.emitOpError("could not prune unused AOT eval captures");
        return WalkResult::interrupt();
      }
    }
    return WalkResult::advance();
  });
  if (specialized.wasInterrupted())
    return failure();

  // Outlined activation bodies use simulation.call with the same fixed
  // context captures as spawned bodies. Specialize singleton callees too,
  // preserving direct state access when a large body stays out of line.
  SmallVector<sim::SimCallOp> calls;
  module.walk([&](sim::SimCallOp call) { calls.push_back(call); });
  DenseMap<Operation *, CaptureSymbolUses> designUses;
  for (sim::SimCallOp call : calls) {
    if (call.getNumOperands() == 0)
      continue;
    sim::SimDesignOp design = call->getParentOfType<sim::SimDesignOp>();
    sim::SimFuncOp callee = design ? symbols.lookupSymbolIn<sim::SimFuncOp>(
                                         design, call.getCalleeAttr())
                                   : sim::SimFuncOp{};
    if (!callee || callee.isExternal() ||
        SymbolTable::getSymbolVisibility(callee) !=
            SymbolTable::Visibility::Private ||
        callee.getNumArguments() != call.getNumOperands() ||
        callee.getNumArguments() == 0 ||
        !isa<sim::ContextType>(callee.getArgument(0).getType()))
      continue;
    // Pure value calls cannot change their ABI here. Do not scan the design's
    // symbol uses unless at least one operand is a specializable projection.
    if (llvm::none_of(call.getOperands().drop_front(), [&](Value actual) {
          return !getFixedCapture(actual, call.getOperand(0)).empty();
        }))
      continue;

    // Rewriting the private function ABI is valid only when this call is its
    // sole symbol use. Counting `simulation.call` operations is insufficient:
    // spawn/callback/eval metadata may reference the same symbol while still
    // requiring its original signature.
    auto &symbolUses = designUses.try_emplace(design, design).first->second;
    if (!symbolUses.isOnlyUse(callee, call))
      continue;

    llvm::BitVector erase(callee.getNumArguments());
    for (unsigned index = 1; index != callee.getNumArguments(); ++index) {
      Value context = call.getOperand(0);
      auto capture = getFixedCapture(call.getOperand(index), context);
      if (capture.empty())
        continue;

      BlockArgument argument = callee.getArgument(index);
      specializeArgument(callee, argument, capture, context);
      if (argument.use_empty())
        erase.set(index);
    }
    if (!erase.any())
      continue;
    if (failed(callee.eraseArguments(erase)))
      return callee.emitOpError(
                 "could not prune specialized direct-call captures"),
             failure();
    call->eraseOperands(erase);
    symbolUses.signatureChanged(callee);
  }
  return success();
}
} // namespace talos::detail
