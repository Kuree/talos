//===- SimulationReferenceLifetimeLowering.cpp - Native ref ownership ---===//

#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Analysis/LocalStorageAnalysis.h"
#include "talos/Analysis/SSAValueAnalysis.h"
#include "talos/Conversion/Passes.h"
#include "talos/Dialect/Native/NativeDialect.h"

#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Pass/Pass.h"
#include "mlir/Transforms/DialectConversion.h"

#include "llvm/ADT/SetVector.h"

#include <map>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMINSTRUMENTREFERENCELIFETIMESPASS
#define GEN_PASS_DEF_TALOSSIMERASEBYTECODEOWNERRELEASESPASS
#include "talos/Conversion/Passes.h.inc"

namespace detail {
namespace {

bool isReferenceView(Operation *operation) {
  return isa<sim::SimRefExtractOp, sim::SimRefDynExtractOp,
             schedule::NativeWordViewOp, sim::SimRefSubelementOp,
             sim::SimRefArrayElementOp, sim::SimArgumentRefFromRefOp,
             sim::SimArgumentRefRetypeOp>(operation);
}

llvm::SetVector<Value> collectReferenceFamily(Value root) {
  llvm::SetVector<Value> family;
  family.insert(root);
  for (size_t index = 0; index != family.size(); ++index) {
    Value reference = family[index];
    for (OpOperand &use : reference.getUses()) {
      Operation *user = use.getOwner();
      if (isReferenceView(user)) {
        for (Value result : user->getResults())
          if (isa<sim::RefType, sim::ArgumentRefType>(result.getType()))
            family.insert(result);
      }
      auto branch = dyn_cast<BranchOpInterface>(user);
      if (!branch)
        continue;
      for (unsigned successorIndex = 0, end = user->getNumSuccessors();
           successorIndex != end; ++successorIndex) {
        Block *successor = user->getSuccessor(successorIndex);
        SuccessorOperands successorOperands =
            branch.getSuccessorOperands(successorIndex);
        for (unsigned
                 argumentIndex = successorOperands.getProducedOperandCount(),
                 argumentEnd = successorOperands.size();
             argumentIndex != argumentEnd; ++argumentIndex)
          if (successorOperands[argumentIndex] == reference)
            family.insert(successor->getArgument(argumentIndex));
      }
    }
  }
  return family;
}

// The references to elements that name one of the references `family` as the
// owner of the array. The array must outlive them (IEEE 1800-2023 6.21,
// 13.5.2).
llvm::SetVector<Value> collectElementReferences(ArrayRef<Value> family) {
  llvm::SetVector<Value> elements;
  auto follow = [&](Value reference) {
    for (Operation *user : reference.getUsers())
      if (isa<sim::SimReferencePathIndexOp, sim::SimReferencePathAssocOp,
              sim::SimReferencePathStringCharacterOp,
              sim::SimReferencePathAggregateElementOp,
              sim::SimReferencePathAggregateSliceOp,
              sim::SimArgumentRefFromPathOp, sim::SimArgumentRefRetypeOp>(user))
        if (!llvm::is_contained(family, user->getResult(0)))
          elements.insert(user->getResult(0));
  };
  for (Value reference : family)
    follow(reference);
  for (size_t index = 0; index != elements.size(); ++index)
    follow(elements[index]);
  return elements;
}

void insertAutomaticOwnerRelease(OpBuilder &builder, Location location,
                                 Value handle, bool bytecodeOnly) {
  auto release = sim::SimRefReleaseOwnerOp::create(builder, location, handle);
  if (bytecodeOnly)
    native::mark<native::BytecodeOwnerRelease>(release);
}

class RefAllocConversion final
    : public OpConversionPattern<sim::SimRefAllocOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimRefAllocOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getInitialValue().empty())
      return failure();
    std::optional<unsigned> width =
        nativeStateWidth(op.getInitialValue().getType());
    if (!width || *width == 0)
      return failure();
    Location location = op.getLoc();
    if (!native::has<native::OwnerReleaseInstrumented>(op))
      return op.emitError("automatic reference lifetime was not instrumented");
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    auto savePlane = [&](Value value) {
      // A wide aggregate's planes are in memory already.
      if (isa<LLVM::LLVMPointerType>(value.getType()))
        return value;
      Value address = entryAlloca(rewriter, location, value.getType(), 1, 1);
      LLVM::StoreOp::create(rewriter, location, value, address, 1);
      return address;
    };
    Value initial = adaptor.getInitialValue().front();
    if (isa<FloatType>(op.getInitialValue().getType()))
      initial =
          arith::BitcastOp::create(rewriter, location,
                                   rewriter.getIntegerType(*nativeStateWidth(
                                       op.getInitialValue().getType())),
                                   initial);
    Value value = savePlane(initial);
    Value unknown = LLVM::ZeroOp::create(rewriter, location, pointer);
    if (adaptor.getInitialValue().size() == 2)
      unknown = savePlane(adaptor.getInitialValue()[1]);
    Value outHandle = entryAlloca(rewriter, location, i64, 1, 8);
    Value invalid = llvmConstant(rewriter, location, i64, UINT64_MAX);
    LLVM::StoreOp::create(rewriter, location, invalid, outHandle, 8);
    Value contextAddress = LLVM::AddressOfOp::create(
        rewriter, location, pointer, "__talos_current_context");
    Value context =
        LLVM::LoadOp::create(rewriter, location, pointer, contextAddress, 8);
    SmallVector<sim::ManagedHandleSlot, 2> rootSlots;
    if (!sim::getManagedHandleSlots(op.getInitialValue().getType(), rootSlots))
      return failure();
    SmallVector<Value> arguments{
        context, llvmConstant(rewriter, location, i64, *width), value, unknown};
    StringRef allocation =
        getNativeRuntimeSymbol(NativeRuntimeEntry::NativeStateAlloc);
    if (!rootSlots.empty()) {
      Value count = llvmConstant(rewriter, location, i64, rootSlots.size());
      Type slotType = LLVM::LLVMStructType::getLiteral(rewriter.getContext(),
                                                       {i64, i32, i32});
      Value slots =
          entryAlloca(rewriter, location, slotType, rootSlots.size(), 8);
      for (auto [index, root] : llvm::enumerate(rootSlots)) {
        Value encoded = LLVM::ZeroOp::create(rewriter, location, slotType);
        encoded = insertValue(
            rewriter, location, encoded,
            llvmConstant(rewriter, location, i64, root.bitOffset), 0);
        encoded = insertValue(
            rewriter, location, encoded,
            llvmConstant(rewriter, location, i32, root.kindMask), 1);
        encoded = insertValue(
            rewriter, location, encoded,
            llvmConstant(rewriter, location, i32,
                         root.conditional ? TALOS_RT_MANAGED_ROOT_SLOT_CANDIDATE
                                          : 0),
            2);
        LLVM::StoreOp::create(
            rewriter, location, encoded,
            byteGEP(rewriter, location, slots,
                    index * sizeof(talos_rt_managed_root_slot_v1)),
            8);
      }
      allocation = getNativeRuntimeSymbol(
          NativeRuntimeEntry::NativeStateAllocWithTypedRoots);
      arguments.push_back(slots);
      arguments.push_back(count);
    }
    arguments.push_back(outHandle);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            SymbolRefAttr::get(rewriter.getContext(), allocation), arguments)
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    Value handle = LLVM::LoadOp::create(rewriter, location, i64, outHandle, 8);
    rewriter.replaceOp(op, handle);
    return success();
  }
};

class AutomaticOwnerReleaseConversion final
    : public OpConversionPattern<sim::SimRefReleaseOwnerOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimRefReleaseOwnerOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getReference().size() != 1)
      return failure();
    emitNativeStateRelease(rewriter, op.getLoc(),
                           adaptor.getReference().front(), true);
    rewriter.eraseOp(op);
    return success();
  }
};

// Clones the pure computation of `value` before `point` when `value` does not
// already dominate it. Returns a null value when it cannot.
Value rematerializeBefore(Value value, Operation *point,
                          DominanceInfo &dominance, unsigned depth = 0) {
  if (dominance.properlyDominates(value, point))
    return value;
  Operation *definition = value.getDefiningOp();
  if (depth == 8 || !definition || definition->getNumRegions() != 0 ||
      !isMemoryEffectFree(definition))
    return {};
  IRMapping mapping;
  for (Value operand : definition->getOperands()) {
    Value available = rematerializeBefore(operand, point, dominance, depth + 1);
    if (!available)
      return {};
    mapping.map(operand, available);
  }
  OpBuilder builder(point);
  Operation *clone = builder.clone(*definition, mapping);
  return clone->getResult(cast<OpResult>(value).getResultNumber());
}

// A disable that ends a named block while the block waits resumes after the
// block, from the suspension (IEEE 1800-2023 9.6.2): no release inside the
// block runs. An owner the block allocates once per activation and that is
// live across one of its suspensions is therefore allocated where the
// activation begins, before the block's control boundary, so that the resume
// edge releases it as it does an owner of the enclosing scope. The store that
// initializes it stays where the block declares it; an initializer the block
// computes, such as a load of another local, is stored there explicitly.
void hoistSuspendedActivationOwners(sim::SimFuncOp function,
                                    ArrayRef<sim::SimRefAllocOp> allocations) {
  SmallVector<sim::SimControlBoundaryOp> boundaries;
  function.walk([&](sim::SimControlBoundaryOp boundary) {
    boundaries.push_back(boundary);
  });
  if (boundaries.empty())
    return;
  DominanceInfo dominance(function);
  analysis::ValueLiveness liveness;
  Region &body = function.getBody();
  for (sim::SimRefAllocOp allocation : allocations) {
    if (native::has<native::OwnerReleaseInstrumented>(allocation))
      continue;
    Block *home = allocation->getBlock();
    // The enclosing activations, outermost first: their bodies form a chain
    // in the dominator tree.
    SmallVector<std::pair<unsigned, sim::SimControlBoundaryOp>> enclosing;
    for (sim::SimControlBoundaryOp boundary : boundaries)
      if (dominance.dominates(boundary.getBody(), home))
        enclosing.push_back({0, boundary});
    if (enclosing.empty())
      continue;
    for (auto &[depth, boundary] : enclosing) {
      Block *entry = boundary.getBody();
      depth = llvm::count_if(enclosing, [&](auto &other) {
        return dominance.properlyDominates(other.second.getBody(), entry);
      });
    }
    llvm::sort(enclosing, llvm::less_first());
    llvm::SetVector<Value> family =
        collectReferenceFamily(allocation.getResult());
    family.set_union(collectElementReferences(family.getArrayRef()));
    for (auto &[depth, boundary] : enclosing) {
      Block *entry = boundary.getBody();
      auto inActivation = [&](Block *block) {
        return dominance.dominates(entry, block);
      };
      // Once per activation: no path from the allocation back to it stays
      // inside the activation.
      bool cyclic = false;
      llvm::SmallPtrSet<Block *, 16> seen;
      SmallVector<Block *> worklist(home->getSuccessors());
      while (!worklist.empty() && !cyclic) {
        Block *block = worklist.pop_back_val();
        if (!inActivation(block) || !seen.insert(block).second)
          continue;
        cyclic = block == home;
        llvm::append_range(worklist, block->getSuccessors());
      }
      if (cyclic)
        continue;
      bool suspended = llvm::any_of(body, [&](Block &block) {
        Operation *terminator = block.getTerminator();
        if (!inActivation(&block) || !sim::isSuspensionOp(terminator) ||
            isa<sim::SimControlBoundaryOp>(terminator))
          return false;
        return llvm::any_of(family, [&](Value reference) {
          return llvm::is_contained(terminator->getOperands(), reference) ||
                 llvm::any_of(terminator->getSuccessors(), [&](Block *next) {
                   return liveness.isLiveIn(reference, next);
                 });
        });
      });
      if (!suspended)
        continue;
      Value declared = allocation.getInitialValue();
      Value initial = rematerializeBefore(declared, boundary, dominance);
      if (!initial) {
        OpBuilder builder(boundary);
        initial = sim::materializeDefaultValue(builder, allocation.getLoc(),
                                               declared.getType());
        if (!initial)
          continue;
        builder.setInsertionPointAfter(allocation);
        sim::SimRefStoreOp::create(builder, allocation.getLoc(), declared,
                                   allocation.getResult());
      }
      allocation->moveBefore(boundary);
      allocation.getInitialValueMutable().assign(initial);
      break;
    }
  }
}

} // namespace

LogicalResult insertAutomaticOwnerReleases(sim::SimFuncOp function,
                                           bool bytecodeLocal) {
  analysis::LocalStorageAnalysis locals(function);
  SmallVector<sim::SimRefAllocOp> allocations;
  // Native lowering keeps private local storage on its invocation's stack
  // (LRM 6.21); only bytecode, which keeps it on the heap, releases it. An
  // allocation bytecode already releases is skipped: that release would make
  // it look shared.
  function.walk([&](sim::SimRefAllocOp allocation) {
    if (!native::has<native::BytecodeOwnerRelease>(allocation) &&
        static_cast<bool>(locals.lookup(allocation.getResult())) ==
            bytecodeLocal)
      allocations.push_back(allocation);
  });
  if (allocations.empty())
    return success();
  if (!bytecodeLocal)
    hoistSuspendedActivationOwners(function, allocations);

  // LRM 6.21: an automatic owner must survive every live spawned/continued
  // use. Plan all exits against one immutable CFG, then split shared edges
  // once, forwarding every departing owner into the same cleanup block.
  DominanceInfo dominance(function);
  analysis::ValueLiveness liveness;
  // A disabled named block resumes after the block (9.6.2): from any
  // suspension in its activation, the blocks its control boundary's body
  // successor dominates, through the boundary's resume edge.
  struct Activation {
    Block *body;
    Block *resume;
    SmallVector<Block *> blocks;
  };
  SmallVector<Activation> activations;
  function.walk([&](sim::SimControlBoundaryOp boundary) {
    Activation &activation = activations.emplace_back(
        Activation{boundary.getBody(), boundary.getResume(), {}});
    for (Block &block : function.getBody())
      if (dominance.dominates(activation.body, &block))
        activation.blocks.push_back(&block);
  });
  struct Release {
    sim::SimRefAllocOp allocation;
    Value representative;
  };
  DenseMap<Operation *, SmallVector<Release>> blockReleases;
  using ExitEdge = std::pair<Operation *, unsigned>;
  DenseMap<ExitEdge, SmallVector<Release>> edgeReleases;
  SmallVector<Operation *> blockOrder;
  SmallVector<ExitEdge> edgeOrder;
  SmallVector<sim::SimRefAllocOp> plannedAllocations;
  for (sim::SimRefAllocOp allocation : allocations) {
    if (native::has<native::OwnerReleaseInstrumented>(allocation))
      continue;
    llvm::SetVector<Value> family =
        collectReferenceFamily(allocation.getResult());

    // Reference ownership is represented by the allocation rather than by an
    // SSA value. A block argument fed by more than one ownership family would
    // make the release path-dependent and may release the selected handle
    // twice. Reject such merges until ownership tokens are explicit in SSA.
    for (Value reference : family) {
      auto argument = dyn_cast<BlockArgument>(reference);
      if (!argument)
        continue;
      Block *owner = argument.getOwner();
      unsigned argumentIndex = argument.getArgNumber();
      llvm::SmallPtrSet<Block *, 8> predecessors;
      for (Block *predecessor : owner->getPredecessors()) {
        if (!predecessors.insert(predecessor).second)
          continue;
        Operation *terminator = predecessor->getTerminator();
        for (auto [successorIndex, successor] :
             llvm::enumerate(predecessor->getSuccessors())) {
          if (successor != owner)
            continue;
          auto branch = dyn_cast<BranchOpInterface>(terminator);
          if (!branch)
            return allocation.emitError(
                "automatic reference block argument has an unsupported "
                "incoming edge");
          SuccessorOperands operands =
              branch.getSuccessorOperands(successorIndex);
          if (argumentIndex >= operands.size() ||
              operands.isOperandProduced(argumentIndex) ||
              !family.contains(operands[argumentIndex]))
            return allocation.emitError(
                "automatic reference block argument merges distinct "
                "ownership origins");
        }
      }
    }

    llvm::SetVector<Value> elements =
        collectElementReferences(family.getArrayRef());
    auto elementLiveInto = [&](Block *block) {
      return llvm::any_of(elements, [&](Value reference) {
        return liveness.isLiveIn(reference, block);
      });
    };

    // An owner live into an activation, or into the block a disable resumes
    // at, stays owned until the activation ends: a release inside it would
    // precede the resume edge's release, or a use after the block, after a
    // disable.
    auto reaches = [&](Block *block) {
      return elementLiveInto(block) ||
             llvm::any_of(family, [&](Value reference) {
               auto argument = dyn_cast<BlockArgument>(reference);
               return liveness.isLiveIn(reference, block) ||
                      (argument && argument.getOwner() == block);
             });
    };
    llvm::SmallPtrSet<Block *, 16> owningActivation;
    for (Activation &activation : activations)
      if (reaches(activation.body) || reaches(activation.resume))
        owningActivation.insert(activation.blocks.begin(),
                                activation.blocks.end());
    auto isLiveInto = [&](Block *block) {
      if (owningActivation.contains(block) || elementLiveInto(block))
        return true;
      for (Value reference : family) {
        if (liveness.isLiveIn(reference, block))
          return true;
        if (auto argument = dyn_cast<BlockArgument>(reference);
            argument && argument.getOwner() == block)
          return true;
      }
      return false;
    };
    auto representativeAt = [&](Operation *operation) -> Value {
      // Erasing a reference preserves its owner's lifetime, but releasing
      // that owner still requires an ordinary storage reference.
      for (Value reference : family)
        if (isa<sim::RefType>(reference.getType()) &&
            dominance.dominates(reference, operation))
          return reference;
      return {};
    };

    llvm::DenseSet<Block *> activeBlocks;
    SmallVector<Block *> worklist{allocation->getBlock()};
    while (!worklist.empty()) {
      Block *block = worklist.pop_back_val();
      if (!activeBlocks.insert(block).second)
        continue;
      Operation *terminator = block->getTerminator();
      Value representative = representativeAt(terminator);
      if (!representative)
        return allocation.emitError(
            "cannot identify an automatic reference on a CFG lifetime exit");

      SmallVector<bool> liveEdges;
      liveEdges.reserve(terminator->getNumSuccessors());
      bool anyLive = false;
      for (Block *successor : terminator->getSuccessors()) {
        bool live = isLiveInto(successor);
        liveEdges.push_back(live);
        anyLive |= live;
        if (live)
          worklist.push_back(successor);
      }

      // A terminator that hands the reference to a callee, such as a task
      // call, uses it until control leaves through a successor edge, so the
      // owner can be released only on those edges.
      bool terminatorUses =
          terminator->getNumSuccessors() != 0 &&
          llvm::any_of(terminator->getOperands(), [&](Value operand) {
            return family.contains(operand) || elements.contains(operand);
          });
      if (!anyLive && !terminatorUses) {
        auto [found, inserted] = blockReleases.try_emplace(terminator);
        if (inserted)
          blockOrder.push_back(terminator);
        found->second.push_back({allocation, representative});
        continue;
      }
      if (llvm::all_of(liveEdges, [](bool live) { return live; }))
        continue;

      auto branch = dyn_cast<BranchOpInterface>(terminator);
      if (!branch)
        return allocation.emitError(
            "cannot split an automatic-reference lifetime exit edge");
      for (unsigned successorIndex = 0, end = terminator->getNumSuccessors();
           successorIndex != end; ++successorIndex) {
        if (liveEdges[successorIndex])
          continue;
        SuccessorOperands successorOperands =
            branch.getSuccessorOperands(successorIndex);
        if (successorOperands.getProducedOperandCount() != 0)
          return allocation.emitError(
              "cannot split a produced automatic-reference CFG edge");
        ExitEdge edge{terminator, successorIndex};
        auto [found, inserted] = edgeReleases.try_emplace(edge);
        if (inserted)
          edgeOrder.push_back(edge);
        found->second.push_back({allocation, representative});
      }
    }
    plannedAllocations.push_back(allocation);
  }
  for (Operation *terminator : blockOrder) {
    OpBuilder builder(terminator);
    for (Release release : blockReleases.lookup(terminator))
      insertAutomaticOwnerRelease(builder, release.allocation.getLoc(),
                                  release.representative, bytecodeLocal);
  }
  for (ExitEdge edge : edgeOrder) {
    auto [terminator, successorIndex] = edge;
    auto branch = cast<BranchOpInterface>(terminator);
    Block *destination = terminator->getSuccessor(successorIndex);
    SuccessorOperands operands = branch.getSuccessorOperands(successorIndex);
    SmallVector<Value> forwarded(operands.getForwardedOperands());
    auto *cleanup = new Block;
    function.getBody().push_back(cleanup);
    for (Value value : forwarded)
      cleanup->addArgument(value.getType(), terminator->getLoc());
    SmallVector<Release> releases = edgeReleases.lookup(edge);
    for (Release release : releases) {
      branch.getSuccessorOperands(successorIndex)
          .getMutableForwardedOperands()
          .append(release.representative);
      cleanup->addArgument(release.representative.getType(),
                           terminator->getLoc());
    }
    terminator->setSuccessor(cleanup, successorIndex);
    OpBuilder builder(cleanup, cleanup->end());
    for (auto [index, release] : llvm::enumerate(releases))
      insertAutomaticOwnerRelease(
          builder, release.allocation.getLoc(),
          cleanup->getArgument(forwarded.size() + index), bytecodeLocal);
    auto forward = cf::BranchOp::create(
        builder, terminator->getLoc(), destination,
        cleanup->getArguments().take_front(forwarded.size()));
    // The edge block exists only for bytecode's releases.
    if (bytecodeLocal)
      native::mark<native::BytecodeOwnerRelease>(forward);
  }
  // Suspensions that resumed in one block share its continuation ID. Where
  // they now resume in blocks of their own, one keeps the ID, and the frame
  // layout gives each other one an unused ID.
  if (!edgeOrder.empty()) {
    std::map<uint32_t, Block *> resumeBlocks;
    for (Block &block : function.getBody()) {
      Operation *terminator = block.getTerminator();
      auto site =
          terminator->getAttrOfType<schedule::ContinuationSiteAttr>("site");
      if (!site)
        continue;
      Block *resume = terminator->getSuccessor(0);
      if (resumeBlocks.try_emplace(site.getId(), resume).first->second !=
          resume)
        terminator->removeAttr("site");
    }
  }
  for (sim::SimRefAllocOp allocation : plannedAllocations) {
    if (bytecodeLocal)
      native::mark<native::BytecodeOwnerRelease>(allocation);
    else
      native::mark<native::OwnerReleaseInstrumented>(allocation);
  }
  return success();
}

LogicalResult
releaseNativeAutomaticState(ModuleOp module,
                            const ReferenceArgumentMap &referenceArguments) {
  SmallVector<sim::SimFuncOp> functions;
  ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
      module, [&](sim::SimFuncOp function) { functions.push_back(function); });
  for (sim::SimFuncOp function : functions) {
    auto arguments = referenceArguments.find(function.getOperation());
    if (arguments == referenceArguments.end() || function.getBody().empty())
      continue;
    SmallVector<sim::SimReturnOp> returns;
    function.walk(
        [&](sim::SimReturnOp operation) { returns.push_back(operation); });
    for (sim::SimReturnOp operation : returns) {
      OpBuilder builder(operation);
      for (unsigned index : arguments->second) {
        if (index >= function.getBody().front().getNumArguments())
          return function.emitError(
              "converted automatic-reference argument index is invalid");
        emitNativeStateRelease(builder, operation.getLoc(),
                               function.getBody().front().getArgument(index),
                               false);
      }
    }
  }
  return success();
}

void populateReferenceLifetimeToLLVMConversionPatterns(
    RewritePatternSet &patterns, TypeConverter &converter) {
  patterns.add<AutomaticOwnerReleaseConversion, RefAllocConversion>(
      converter, patterns.getContext());
}

} // namespace detail

namespace {

class TalosSimInstrumentReferenceLifetimesPass
    : public impl::TalosSimInstrumentReferenceLifetimesPassBase<
          TalosSimInstrumentReferenceLifetimesPass> {
public:
  using Base::Base;
  void runOnOperation() override {
    if (failed(detail::insertAutomaticOwnerReleases(getOperation(),
                                                    bytecodeLocal)))
      signalPassFailure();
  }
};

class TalosSimEraseBytecodeOwnerReleasesPass
    : public impl::TalosSimEraseBytecodeOwnerReleasesPassBase<
          TalosSimEraseBytecodeOwnerReleasesPass> {
public:
  void runOnOperation() override {
    SmallVector<Operation *> releases;
    SmallVector<cf::BranchOp> edges;
    getOperation().walk([&](Operation *operation) {
      if (!native::has<native::BytecodeOwnerRelease>(operation))
        return;
      if (isa<sim::SimRefAllocOp>(operation))
        native::remove<native::BytecodeOwnerRelease>(operation);
      else if (auto forward = dyn_cast<cf::BranchOp>(operation))
        edges.push_back(forward);
      else
        releases.push_back(operation);
    });
    for (Operation *release : releases)
      release->erase();
    // Each edge block now only forwards its edge: fold it back into the edge.
    for (cf::BranchOp forward : edges) {
      Block *edge = forward->getBlock();
      if (&edge->front() != forward.getOperation()) {
        forward.emitError("a bytecode release edge holds other operations");
        return signalPassFailure();
      }
      for (BlockOperand &use : llvm::make_early_inc_range(edge->getUses())) {
        Operation *terminator = use.getOwner();
        unsigned successorIndex = use.getOperandNumber();
        auto branch = dyn_cast<BranchOpInterface>(terminator);
        if (!branch || branch.getSuccessorOperands(successorIndex)
                               .getProducedOperandCount() != 0) {
          terminator->emitError("cannot fold a bytecode release edge");
          return signalPassFailure();
        }
        SuccessorOperands incoming =
            branch.getSuccessorOperands(successorIndex);
        SmallVector<Value> operands;
        for (Value operand : forward.getDestOperands()) {
          auto argument = dyn_cast<BlockArgument>(operand);
          operands.push_back(argument && argument.getOwner() == edge
                                 ? incoming[argument.getArgNumber()]
                                 : operand);
        }
        incoming.getMutableForwardedOperands().assign(operands);
        terminator->setSuccessor(forward.getDest(), successorIndex);
      }
      edge->erase();
    }
  }
};

} // namespace
} // namespace talos
