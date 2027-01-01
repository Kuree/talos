//===- FuseClockedKernelsBuild.cpp - Clocked kernel functions -------------===//
//
// ClockedKernelFusion's kernels: each plan's function, which runs its members
// in order in one activation, and its NBA roots, stored at their statements,
// read late through snapshots or updated after the last member
// (PendingNBAAnalysis finds the late reads).
//
//===----------------------------------------------------------------------===//

#include "ClockedKernelFusion.h"

#include "ComputeFusion.h"
#include "talos/Analysis/ActivationMemoryAnalysis.h"
#include "talos/Analysis/ActivationPhaseAnalysis.h"
#include "talos/Analysis/ClockInferenceAnalysis.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/OrderedDenseAnalysis.h"
#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationTypes.h"

#include "mlir/Analysis/DataFlow/ConstantPropagationAnalysis.h"
#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/Analysis/DataFlow/DenseAnalysis.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/ViewLikeInterface.h"

#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/DepthFirstIterator.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace talos {

namespace {

using analysis::ActivationMemoryAnalysis;

/// Snapshots copy the root once per activation. Wider roots keep their NBA.
constexpr uint64_t maximumSnapshotBits = 2048;

/// A delayed update keeps its value and target operands, sets a flag and
/// tests it at the end of the kernel: about as much work as copying this many
/// bits of a snapshot. Roots read late whose snapshot is cheaper than their
/// delayed updates use the snapshot.
constexpr uint64_t delayedUpdateBits = 256;

/// The storage root a handle may select, if it is a known storage root.
std::optional<uint64_t> storageRoot(Value value,
                                    const analysis::HandleFacts &facts) {
  auto found = facts.find(value);
  if (found == facts.end() || !found->second.descriptor ||
      found->second.resource != schedule::ComputeResourceKind::Storage)
    return std::nullopt;
  return *found->second.descriptor;
}

/// Remove the termination polls LowerUnit leaves after direct calls. Fusion
/// eligibility excludes every scheduler-writing operation from the members
/// and their callees, so these polls cannot observe a new request during the
/// kernel activation.
void removeTerminationPolls(sim::SimFuncOp function) {
  SmallVector<cf::CondBranchOp> polls;
  function.walk([&](cf::CondBranchOp branch) {
    auto requested =
        branch.getCondition().getDefiningOp<sim::SimTerminationRequestedOp>();
    if (requested &&
        isa<sim::SimReturnOp>(branch.getTrueDest()->getTerminator()))
      polls.push_back(branch);
  });
  OpBuilder builder(function.getContext());
  for (cf::CondBranchOp branch : polls) {
    auto requested =
        branch.getCondition().getDefiningOp<sim::SimTerminationRequestedOp>();
    Block *source = branch->getBlock();
    Block *continuation = branch.getFalseDest();
    SmallVector<Value> operands(branch.getFalseDestOperands());
    Location location = branch.getLoc();
    branch.erase();
    if (requested->use_empty())
      requested.erase();
    builder.setInsertionPointToEnd(source);
    cf::BranchOp::create(builder, location, continuation, operands);
  }
  for (auto block = function.getBody().begin(), end = function.getBody().end();
       block != end;) {
    Block &current = *block++;
    if (&current != &function.getBody().front() &&
        current.hasNoPredecessors() && current.without_terminator().empty() &&
        isa<sim::SimReturnOp>(current.getTerminator()))
      current.erase();
  }
}

/// The NBA classes (roots, or individual sites) of the current kernel
/// activation that may already have executed. Such an NBA has not updated its
/// root yet (4.9.4), so a direct store there would be visible early to a
/// later read of the root.
class PendingLattice final : public dataflow::AbstractDenseLattice {
public:
  using AbstractDenseLattice::AbstractDenseLattice;
  ChangeResult join(const llvm::BitVector &more) {
    if (more.size() > roots.size())
      roots.resize(more.size());
    llvm::BitVector next = roots;
    next |= more;
    if (next == roots)
      return ChangeResult::NoChange;
    roots = std::move(next);
    return ChangeResult::Change;
  }
  ChangeResult join(const AbstractDenseLattice &rhs) override {
    return join(static_cast<const PendingLattice &>(rhs).roots);
  }
  void print(raw_ostream &os) const override { os << roots.count(); }
  llvm::BitVector roots;
};

class PendingNBAAnalysis final
    : public analysis::OrderedDenseForwardDataFlowAnalysis<PendingLattice> {
public:
  PendingNBAAnalysis(DataFlowSolver &solver,
                     const DenseMap<Operation *, unsigned> &enqueues,
                     unsigned roots)
      : OrderedDenseForwardDataFlowAnalysis(solver), enqueues(enqueues),
        roots(roots) {}
  LogicalResult visitOperation(Operation *op, const PendingLattice &before,
                               PendingLattice *after) override {
    llvm::BitVector state = before.roots;
    state.resize(roots);
    if (auto found = enqueues.find(op); found != enqueues.end())
      state.set(found->second);
    propagateIfChanged(after, after->join(state));
    return success();
  }
  void visitBlockTransfer(Block *block, ProgramPoint *point, Block *predecessor,
                          const PendingLattice &before,
                          PendingLattice *after) override {
    // The kernel's wait starts a new activation after the NBA region.
    if (sim::isSuspensionOp(predecessor->getTerminator())) {
      propagateIfChanged(after, after->join(llvm::BitVector(roots)));
      return;
    }
    propagateIfChanged(after, after->join(before.roots));
  }
  void setToEntryState(PendingLattice *lattice) override {
    propagateIfChanged(lattice, lattice->join(llvm::BitVector(roots)));
  }

private:
  const DenseMap<Operation *, unsigned> &enqueues;
  unsigned roots;
};

} // namespace

IntegerAttr
ClockedKernelFusion::completionCounter(ArrayRef<sim::SimFuncOp> readers) {
  sim::SimFuncOp first = readers.front();
  OpBuilder builder(first);
  SmallVector<Attribute> names;
  for (sim::SimFuncOp reader : readers)
    names.push_back(reader.getSymNameAttr());
  auto &id = completionCounters[builder.getArrayAttr(names)];
  if (id)
    return id;
  // A private two-state counter starts at zero (IEEE 1800-2023 Table 6-7).
  // A reader runs once and returns at most once. A skipped return keeps the
  // count below the number of readers and so the queue in place.
  Type count = builder.getI32Type();
  uint64_t index = nextStorage++;
  id = builder.getI64IntegerAttr(index);
  if (codeUnitScopes.empty())
    for (auto unit : design.getOps<sim::SimCodeUnitDeclOp>())
      codeUnitScopes.try_emplace(unit.getId(), unit.getScopeId());
  uint64_t scope = codeUnitScopes.lookup(*first.getCodeUnitId());
  auto declaration = sim::SimStorageDeclOp::create(
      builder, first.getLoc(), index, scope, count,
      sim::Lifetime::Design, StringAttr{}, StringAttr{},
      schedule::ComputeObservabilityKindAttr::get(
          design.getContext(), schedule::ComputeObservabilityKind::Invisible),
      sim::VPITypeSemanticsAttr{});
  sim::set<sim::metadata::InternalState>(declaration, builder.getUnitAttr());
  for (sim::SimFuncOp reader : readers)
    for (Block &block : reader.getBody()) {
      if (!isa<sim::SimReturnOp>(block.getTerminator()))
        continue;
      builder.setInsertionPoint(block.getTerminator());
      Location loc = block.getTerminator()->getLoc();
      Value ref = sim::SimContextStorageOp::create(
          builder, loc, sim::RefType::get(design.getContext(), count),
          reader.getArgument(0), id);
      Value returned = sim::SimRefLoadOp::create(builder, loc, count, ref);
      Value one = arith::ConstantOp::create(builder, loc,
                                            builder.getI32IntegerAttr(1));
      Value next = arith::AddIOp::create(builder, loc, returned, one);
      sim::SimRefStoreOp::create(builder, loc, next, ref);
    }
  return id;
}

bool ClockedKernelFusion::calleeUsesSourceRandom(sim::SimCallOp call) {
  sim::SimFuncOp root = symbols->lookup<sim::SimFuncOp>(call.getCallee());
  if (!root || root.isExternal())
    return true;
  if (auto cached = sourceRandomCallees.find(root);
      cached != sourceRandomCallees.end())
    return cached->second;
  SmallVector<sim::SimFuncOp, 8> pending{root};
  llvm::SmallPtrSet<Operation *, 8> visited;
  bool uses = false;
  while (!pending.empty() && !uses) {
    sim::SimFuncOp current = pending.pop_back_val();
    if (!visited.insert(current).second)
      continue;
    current.walk([&](Operation *operation) {
      if (usesSourceRandom(operation) ||
          isa<sim::SimSpawnOp, sim::SimDPICallOp, sim::SimTaskCallOp,
              sim::SimClassVirtualCallOp, sim::SimClassVirtualTaskCallOp,
              sim::SimProcessCurrentOp, sim::SimProcessRandomStateOp,
              sim::SimProcessSetRandomStateOp>(operation)) {
        uses = true;
        return WalkResult::interrupt();
      }
      if (auto nested = dyn_cast<sim::SimCallOp>(operation)) {
        sim::SimFuncOp callee =
            symbols->lookup<sim::SimFuncOp>(nested.getCallee());
        if (!callee || callee.isExternal()) {
          uses = true;
          return WalkResult::interrupt();
        }
        pending.push_back(callee);
      }
      return WalkResult::advance();
    });
  }
  sourceRandomCallees[root] = uses;
  return uses;
}

void ClockedKernelFusion::buildKernel(Plan &plan) {
  std::vector<Member> &members = *plan.members;
  size_t count = members.size();
  ArrayRef<unsigned> sequence = plan.sequence;
  unsigned waitMember = plan.waitMember;
  uint64_t classRoot = plan.key.first;
  Member &first = members[sequence.front()];
  Location location = first.function.getLoc();
  OpBuilder builder = OpBuilder::atBlockEnd(&design.getBody().front());
  SmallVector<NamedAttribute> attributes;
  sim::SimFuncOp anchor =
      readable
          ? symbols->lookup<sim::SimFuncOp>(plan.insertionSpawn.getCallee())
          : first.function;
  if (IntegerAttr codeUnit = anchor.getCodeUnitIdAttr())
    attributes.emplace_back(anchor.getCodeUnitIdAttrName(), codeUnit);
  unsigned symbolCounter = 0;
  SmallString<48> base;
  if (plan.sharedWait)
    ("__talos_shared_wait_" + Twine(classRoot)).toVector(base);
  else
    ("__talos_clocked_" + Twine(classRoot) + "_" + Twine(plan.key.second))
        .toVector(base);
  SmallString<48> name = SymbolTable::generateSymbolName<48>(
      base,
      [&](StringRef candidate) {
        return symbols->lookup(candidate) != nullptr;
      },
      symbolCounter);
  sim::SimFuncOp kernel = sim::SimFuncOp::create(
      builder, location, name,
      FunctionType::get(design.getContext(), plan.inputTypes, TypeRange{}),
      anchor.getEntryKind(), attributes, plan.argumentAttrs);
  symbols->insert(kernel);
  SymbolTable::setSymbolVisibility(kernel, SymbolTable::Visibility::Private);
  schedule::addEvalRoles(kernel, schedule::EvalRole::ClockedKernel);
  // Arming the wait has no side effects. The body first reads its inputs
  // when the selected edge occurs (9.4.2, Table 9-2).
  if (plan.afterTimeZero)
    schedule::set<schedule::Field::ClockedAfterTimeZero>(kernel,
                                                         builder.getUnitAttr());

  Block &entry = kernel.getBody().front();
  Block *wait = new Block;
  kernel.getBody().push_back(wait);
  std::vector<IRMapping> mappings(count);
  for (auto [index, member] : llvm::enumerate(members))
    for (auto [argument, fused] :
         llvm::zip_equal(member.function.getBody().front().getArguments(),
                         member.fusedArguments))
      mappings[index].map(argument, entry.getArgument(fused));
  for (unsigned index : sequence) {
    Member &member = members[index];
    for (Block *source : member.bodyBlocks) {
      Block *cloned = new Block;
      kernel.getBody().push_back(cloned);
      mappings[index].map(source, cloned);
      for (BlockArgument argument : source->getArguments())
        mappings[index].map(argument, cloned->addArgument(argument.getType(),
                                                          argument.getLoc()));
    }
  }
  for (auto [position, index] : llvm::enumerate(sequence)) {
    Block *next = position + 1 == count
                      ? wait
                      : mappings[sequence[position + 1]].lookup(
                            members[sequence[position + 1]].body);
    mappings[index].map(members[index].wait, next);
  }
  // The wait resumes into a block of its own, so state captured at the
  // start of an activation is captured exactly once per activation even if
  // the first member begins with a loop.
  Block *activation = new Block;
  kernel.getBody().getBlocks().insert(std::next(Region::iterator(wait)),
                                      activation);
  {
    OpBuilder start = OpBuilder::atBlockEnd(activation);
    cf::BranchOp::create(start, location,
                         mappings[sequence.front()].lookup(first.body));
  }

  auto cloneMemberOperation = [&](unsigned index, Operation &operation) {
    sim::SimFuncOp member = members[index].function;
    IRMapping &mapping = mappings[index];
    auto codeUnit = member.getCodeUnitIdAttr();
    bool needsSource = usesSourceRandom(&operation);
    if (!needsSource)
      if (auto call = dyn_cast<sim::SimCallOp>(&operation))
        needsSource = calleeUsesSourceRandom(call);
    if (!codeUnit || !randomSources.contains(codeUnit.getUInt()) ||
        !needsSource) {
      builder.clone(operation, mapping);
      return;
    }
    // A draw or a call that reaches one uses its source process's RNG. In
    // particular, a call can create and seed objects in another function
    // (IEEE 1800-2023 18.14.1).
    Value context = mapping.lookup(member.getArgument(0));
    Value binding = sim::SimRandomSourceEnterOp::create(
        builder, operation.getLoc(), context, codeUnit);
    builder.clone(operation, mapping);
    sim::SimRandomSourceLeaveOp::create(builder, operation.getLoc(), context,
                                        binding);
  };
  builder.setInsertionPointToStart(&entry);
  for (unsigned index : sequence)
    for (Operation *operation : members[index].preamble)
      cloneMemberOperation(index, *operation);
  cf::BranchOp::create(builder, location, wait);
  builder.setInsertionPointToStart(wait);
  for (unsigned index : sequence)
    for (Operation &operation : members[index].wait->without_terminator())
      cloneMemberOperation(index, operation);
  Operation *suspend = builder.clone(*members[waitMember].wait->getTerminator(),
                                     mappings[waitMember]);
  suspend->setSuccessor(activation, 0);
  // The Inactive marker puts the kernel after ordinary Active readers.
  // Its ClockedKernel role keeps it ahead of the actual #0 batch and
  // lets its writes wake more Active work (IEEE 1800-2023 4.5, 4.7).
  if (plan.deferred)
    suspend->setAttr("resume_region",
                     sim::EventRegionAttr::get(design.getContext(),
                                               sim::EventRegion::Inactive));
  for (unsigned index : sequence) {
    Member &member = members[index];
    // A dominating definition can occur later in the region's block list.
    // Traverse from the activation entry so it is mapped before its uses.
    for (Block *source : llvm::depth_first(member.body)) {
      if (source == member.wait)
        continue;
      builder.setInsertionPointToEnd(mappings[index].lookup(source));
      for (Operation &operation : *source)
        cloneMemberOperation(index, operation);
    }
  }
  // Reads of a member's own clock see the class source, which is current
  // when the kernel runs; the member's copy may not have been updated yet
  // (admission above, 23.3.3, 4.9.1).
  unsigned redirectedClockReads = 0;
  for (unsigned index : sequence) {
    Member &member = members[index];
    if (!member.redirectClockReads)
      continue;
    uint64_t root = member.origin;
    for (auto copy = phases->getCopies().find(root);
         copy != phases->getCopies().end();
         copy = phases->getCopies().find(root))
      root = copy->second.source;
    Value context;
    for (BlockArgument argument :
         member.function.getBody().front().getArguments())
      if (isa<sim::ContextType>(argument.getType()))
        context = mappings[index].lookup(argument);
    if (!context)
      return design.emitError("clocked kernel member without a context"),
             signalPassFailure();
    for (Operation *read : member.clockReads) {
      Operation *cloned =
          mappings[index].lookup(read->getResult(0)).getDefiningOp();
      OpBuilder redirect(cloned);
      Type produced = read->getResult(0).getType();
      Type type = rootType(root);
      Value value;
      if (root >= ActivationMemoryAnalysis::netRootTag) {
        Value net = sim::SimContextNetOp::create(
            redirect, cloned->getLoc(),
            sim::NetType::get(design.getContext(), type), context,
            redirect.getI64IntegerAttr(root &
                                       ~ActivationMemoryAnalysis::netRootTag));
        value =
            sim::SimNetReadOp::create(redirect, cloned->getLoc(), type, net);
      } else {
        Value reference = sim::SimContextStorageOp::create(
            redirect, cloned->getLoc(),
            sim::RefType::get(design.getContext(), type), context, root);
        value = sim::SimRefLoadOp::create(redirect, cloned->getLoc(), type,
                                          reference);
      }
      if (type != produced)
        value = sim::SimLogicFromBitsOp::create(redirect, cloned->getLoc(),
                                                produced, value);
      cloned->getResult(0).replaceAllUsesWith(value);
      cloned->erase();
      ++redirectedClockReads;
    }
  }
  removeTerminationPolls(kernel);

  builder.setInsertionPoint(plan.insertionSpawn);
  sim::SimSpawnOp::create(builder, location, kernel.getSymNameAttr(),
                          plan.operands, ArrayAttr{}, ArrayAttr{});
  for (Member &member : members) {
    if (readable && member.spawn != plan.insertionSpawn) {
      // Keep its source thread, parent, origin, and RNG split in the
      // original spawn order. This member has no blocking side effects or
      // foreign calls. Only its captured NBAs run, in the shared body.
      Region &body = member.function.getBody();
      body.dropAllReferences();
      body.getBlocks().clear();
      Block *entry = member.function.addEntryBlock();
      auto *exit = new Block;
      body.push_back(exit);
      builder.setInsertionPointToEnd(entry);
      sim::SimSuspendForeverOp::create(builder, location, ValueRange{},
                                       schedule::ContinuationSiteAttr{},
                                       sim::EventRegionAttr{}, exit);
      builder.setInsertionPointToEnd(exit);
      sim::SimReturnOp::create(builder, location, ValueRange{});
      continue;
    }
    member.spawn.erase();
    symbols->erase(member.function);
  }
  builtKernel = true;
  ++kernels;
  fusedMembers += count;

  if (readable) {
    if (report)
      llvm::errs() << "talos read clocked kernel: " << kernel.getSymName()
                   << " members=" << count << " source NBAs retained\n";
    return;
  }
  if (plan.sharedWait) {
    ++sharedWaits;
    if (report)
      llvm::errs() << "talos shared wait: " << kernel.getSymName()
                   << " members=" << count << '\n';
    return;
  }

  // Late reads. A read executed after an NBA site of its root must see
  // the incoming value (4.9.4); find them with a forward may-dataflow over
  // the activation CFG.
  SmallVector<uint64_t> rootList(plan.eligibleRoots.begin(),
                                 plan.eligibleRoots.end());
  llvm::sort(rootList);
  DenseMap<uint64_t, unsigned> rootIndex;
  for (auto [index, root] : llvm::enumerate(rootList))
    rootIndex[root] = index;
  analysis::HandleDataflowResult handleProofs = provenance->analyze(kernel);
  const analysis::HandleFacts &facts = handleProofs.facts;
  llvm::BitVector unsupported(rootList.size());
  enum class EventKind { Enqueue, Read, OpaqueRead };
  struct Event {
    EventKind kind;
    unsigned root;
    Operation *operation;
  };
  SmallVector<Block *> blocks;
  {
    SmallVector<Block *> pending{activation};
    DenseSet<Block *> seen;
    while (!pending.empty()) {
      Block *block = pending.pop_back_val();
      if (block == wait || !seen.insert(block).second)
        continue;
      blocks.push_back(block);
      for (Block *successor : block->getSuccessors())
        pending.push_back(successor);
    }
  }
  DenseMap<Block *, SmallVector<Event>> events;
  auto eligibleIndex = [&](Value value) -> std::optional<unsigned> {
    std::optional<uint64_t> root = storageRoot(value, facts);
    if (!root)
      return std::nullopt;
    auto found = rootIndex.find(*root);
    if (found == rootIndex.end())
      return std::nullopt;
    return found->second;
  };
  auto markAllUnsupported = [&] { unsupported.set(); };
  for (Block *block : blocks) {
    SmallVector<Event> &list = events[block];
    block->walk([&](Operation *operation) {
      bool nested = operation->getBlock() != block;
      if (auto enqueue = dyn_cast<sim::SimNBAEnqueueOp>(operation)) {
        std::optional<unsigned> index = eligibleIndex(enqueue.getDestination());
        if (!index)
          return;
        auto reference =
            dyn_cast<sim::RefType>(enqueue.getDestination().getType());
        auto view =
            enqueue.getDestination().getDefiningOp<sim::SimRefDynExtractOp>();
        // An NBA view clips to its immediate input, which can be a struct
        // member or an array lane inside a larger physical root. A direct
        // store retains only the root's bounds. Preserve the captured NBA
        // unless that loses no narrower boundary (IEEE 1800-2023 11.5.1).
        bool needsClipping =
            view &&
            *sim::getPackedWidth(view.getResult().getType().getElementType()) >
                *sim::getPackedWidth(
                    view.getInput().getType().getElementType());
        if (view) {
          auto parent = facts.find(view.getInput());
          auto selected = facts.find(view.getResult());
          auto exactAddress = [&](Value value) {
            auto proof = handleProofs.certificates.find(value);
            return proof != handleProofs.certificates.end() &&
                   proof->second.constantAddress;
          };
          bool wholeRoot =
              parent != facts.end() && !parent->second.dynamic &&
              parent->second.low == 0 &&
              parent->second.width == parent->second.rootWidth &&
              sim::getPackedWidth(view.getInput().getType().getElementType()) ==
                  parent->second.rootWidth;
          bool contained =
              parent != facts.end() && selected != facts.end() &&
              !parent->second.dynamic && !selected->second.dynamic &&
              exactAddress(view.getInput()) && exactAddress(view.getResult()) &&
              selected->second.low >= parent->second.low &&
              selected->second.low - parent->second.low <=
                  parent->second.width &&
              selected->second.width <=
                  parent->second.width -
                      (selected->second.low - parent->second.low);
          needsClipping |= !wholeRoot && !contained;
        }
        if (nested || enqueue.getDelay() || enqueue.getClockingOutputAttr() ||
            !reference || needsClipping ||
            reference.getElementType() != enqueue.getValue().getType())
          unsupported.set(*index);
        else
          list.push_back({EventKind::Enqueue, *index, operation});
        if (eligibleIndex(enqueue.getValue()))
          unsupported.set(*eligibleIndex(enqueue.getValue()));
        return;
      }
      if (auto load = dyn_cast<sim::SimRefLoadOp>(operation)) {
        if (std::optional<unsigned> index = eligibleIndex(load.getReference()))
          list.push_back({EventKind::Read, *index, operation});
        return;
      }
      if (auto copy = dyn_cast<sim::SimRefCopyOp>(operation)) {
        if (std::optional<unsigned> index = eligibleIndex(copy.getSource()))
          list.push_back({EventKind::Read, *index, operation});
        if (std::optional<unsigned> index =
                eligibleIndex(copy.getDestination()))
          unsupported.set(*index);
        return;
      }
      if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
        for (Value operand : call->getOperands())
          if (std::optional<unsigned> index = eligibleIndex(operand))
            unsupported.set(*index);
        auto callee =
            symbols->lookup<sim::SimFuncOp>(call.getCalleeAttr().getValue());
        ArrayAttr summary = callee ? callee.getEffectSummaryAttr() : nullptr;
        if (!summary) {
          markAllUnsupported();
          return;
        }
        for (auto effect : summary.getAsRange<schedule::ComputeEffectAttr>()) {
          if (effect.getTarget() == schedule::ComputeTargetKind::Formal ||
              effect.getTarget() == schedule::ComputeTargetKind::Local)
            continue;
          std::optional<uint64_t> root = effectRoot(effect);
          if (!root) {
            if (isAccess(effect.getEffect()))
              markAllUnsupported();
            continue;
          }
          auto found = rootIndex.find(*root);
          if (found == rootIndex.end())
            continue;
          if (isWrite(effect.getEffect()))
            unsupported.set(found->second);
          else if (effect.getEffect() == schedule::ComputeEffectKind::Read)
            list.push_back({EventKind::OpaqueRead, found->second, operation});
        }
        return;
      }
      if (isa<ViewLikeOpInterface>(operation))
        return;
      // Any other use of an eligible root's handle, including immediate
      // stores, is outside the contract.
      for (Value operand : operation->getOperands())
        if (std::optional<unsigned> index = eligibleIndex(operand))
          unsupported.set(*index);
    });
  }
  DenseMap<Operation *, unsigned> enqueues;
  for (Block *block : blocks)
    for (const Event &event : events[block])
      if (event.kind == EventKind::Enqueue)
        enqueues[event.operation] = event.root;
  SmallVector<SmallVector<Operation *>> lateReads(rootList.size());
  llvm::BitVector opaqueLate(rootList.size());
  {
    DataFlowSolver pending;
    pending.load<dataflow::DeadCodeAnalysis>();
    pending.load<dataflow::SparseConstantPropagation>();
    pending.load<PendingNBAAnalysis>(enqueues, rootList.size());
    if (failed(pending.initializeAndRun(kernel)))
      unsupported.set();
    for (Block *block : blocks)
      for (const Event &event : events[block]) {
        if (event.kind == EventKind::Enqueue)
          continue;
        const auto *state = pending.lookupState<PendingLattice>(
            pending.getProgramPointBefore(event.operation));
        // Without a state the read is unreachable; keep the NBA anyway.
        if (!state) {
          unsupported.set(event.root);
          continue;
        }
        if (event.root >= state->roots.size() || !state->roots.test(event.root))
          continue;
        if (event.kind == EventKind::OpaqueRead)
          opaqueLate.set(event.root);
        else
          lateReads[event.root].push_back(event.operation);
      }
  }

  // Roots read late. Each NBA site of such a root may keep its value and
  // the operands of its target (4.9.4) in activation-local slots and set a
  // flag instead; the kernel then applies the flagged updates after its
  // last member, in execution order (4.6(b)), as Verilator's V3Delayed
  // does. Every read before that sees the incoming value, at a cost that
  // grows with the updates instead of the root. A site that may run twice
  // in one activation would need a queue. Late reads that are views of the
  // whole root may instead read a snapshot of its incoming value.
  // The commit runs where the activation ends; every path there passes
  // through the entry block and then the block the wait resumes into.
  auto dominatesCommit = [&](Value value) {
    Block *owner = isa<BlockArgument>(value)
                       ? cast<BlockArgument>(value).getOwner()
                       : value.getDefiningOp()->getBlock();
    return owner == &entry || owner == activation;
  };
  // Values the commit can use directly or recreate; the others are
  // captured at the site.
  auto rematerializable = [&](Value value) {
    if (dominatesCommit(value))
      return true;
    Operation *definition = value.getDefiningOp();
    return definition &&
           (definition->hasTrait<OpTrait::ConstantLike>() ||
            isa<sim::SimContextStorageOp>(definition)) &&
           llvm::all_of(definition->getOperands(), dominatesCommit);
  };
  struct DelayedSite {
    sim::SimNBAEnqueueOp enqueue;
    unsigned root;
    /// Views from the target back toward its root handle.
    SmallVector<Operation *> chain{};
    /// How many sites may run before this one; orders the commit.
    unsigned position = 0;
  };
  SmallVector<DelayedSite> delays;
  llvm::BitVector delayed(rootList.size());
  SmallVector<uint64_t> delayedCost(rootList.size());
  {
    for (unsigned index = 0; index != rootList.size(); ++index)
      if (!unsupported.test(index) &&
          (!lateReads[index].empty() || opaqueLate.test(index)))
        delayed.set(index);
    SmallVector<DelayedSite> sites;
    DenseMap<Operation *, unsigned> siteIndices;
    for (Block *block : blocks)
      for (const Event &event : events[block])
        if (event.kind == EventKind::Enqueue && delayed.test(event.root)) {
          siteIndices[event.operation] = sites.size();
          sites.push_back(
              {cast<sim::SimNBAEnqueueOp>(event.operation), event.root});
        }
    DataFlowSolver order;
    order.load<dataflow::DeadCodeAnalysis>();
    order.load<dataflow::SparseConstantPropagation>();
    order.load<PendingNBAAnalysis>(siteIndices, sites.size());
    if (!sites.empty() && failed(order.initializeAndRun(kernel)))
      delayed.reset();
    auto capturable = [&](Value value) {
      return rematerializable(value) || sim::hasKnownZero(value.getType());
    };
    for (auto [index, site] : llvm::enumerate(sites)) {
      if (!delayed.test(site.root))
        continue;
      const auto *state = order.lookupState<PendingLattice>(
          order.getProgramPointBefore(site.enqueue));
      // A site in its own past may run again before the commit.
      bool once =
          state && !(index < state->roots.size() && state->roots.test(index));
      bool supported = once && capturable(site.enqueue.getValue());
      Value target = site.enqueue.getDestination();
      while (Operation *definition = target.getDefiningOp()) {
        if (!isa<sim::SimRefSubelementOp, sim::SimRefArrayElementOp,
                 sim::SimRefExtractOp, sim::SimRefDynExtractOp>(definition))
          break;
        site.chain.push_back(definition);
        target = cast<ViewLikeOpInterface>(definition).getViewSource();
        for (Value operand : definition->getOperands())
          if (operand != target && !capturable(operand))
            supported = false;
      }
      if (!supported || !rematerializable(target)) {
        delayed.reset(site.root);
        continue;
      }
      site.position = state->roots.count();
      delayedCost[site.root] +=
          delayedUpdateBits +
          sim::getProvenanceSpan(site.enqueue.getValue().getType())
              .value_or(maximumSnapshotBits);
    }
    for (DelayedSite &site : sites)
      if (delayed.test(site.root))
        delays.push_back(std::move(site));
    // A site that may precede another has fewer sites that may precede it.
    llvm::stable_sort(delays,
                      [](const DelayedSite &lhs, const DelayedSite &rhs) {
                        return lhs.position < rhs.position;
                      });
  }
  struct Snapshot {
    Value base;
    SmallVector<std::pair<Operation *, SmallVector<Operation *>>> reads;
  };
  llvm::MapVector<unsigned, Snapshot> snapshots;
  for (unsigned index = 0; index != rootList.size(); ++index) {
    if (unsupported.test(index) || lateReads[index].empty() ||
        opaqueLate.test(index))
      continue;
    Snapshot snapshot;
    uint64_t snapshotBits = 0;
    bool ok = true;
    for (Operation *read : lateReads[index]) {
      Value reference = read->getOperand(0);
      SmallVector<Operation *> chain;
      while (Operation *definition = reference.getDefiningOp()) {
        if (!isa<sim::SimRefSubelementOp, sim::SimRefArrayElementOp,
                 sim::SimRefExtractOp, sim::SimRefDynExtractOp>(definition))
          break;
        chain.push_back(definition);
        reference = cast<ViewLikeOpInterface>(definition).getViewSource();
      }
      bool argument = isa<BlockArgument>(reference) &&
                      cast<BlockArgument>(reference).getOwner() == &entry;
      bool context = static_cast<bool>(
          reference.getDefiningOp<sim::SimContextStorageOp>());
      std::optional<uint64_t> whole = wholeStorageRoot(reference, facts);
      auto type = dyn_cast<sim::RefType>(reference.getType());
      std::optional<uint64_t> span =
          type ? sim::getProvenanceSpan(type.getElementType()) : std::nullopt;
      if ((!argument && !context) || !whole || *whole != rootList[index] ||
          !span || *span > maximumSnapshotBits ||
          (snapshot.base && snapshot.base.getType() != reference.getType())) {
        ok = false;
        break;
      }
      snapshotBits = *span;
      if (!snapshot.base || argument)
        snapshot.base = reference;
      snapshot.reads.push_back({read, std::move(chain)});
    }
    if (ok && delayed.test(index) && delayedCost[index] < snapshotBits)
      ok = false;
    if (ok) {
      snapshots[index] = std::move(snapshot);
      delayed.reset(index);
    }
  }
  for (unsigned index = 0; index != rootList.size(); ++index)
    if (!lateReads[index].empty() || opaqueLate.test(index))
      if (!snapshots.count(index) && !delayed.test(index))
        unsupported.set(index);
  // The roots the kernel stores directly before and after startup
  // (see ObserverModel). The held-state proof (planRoots) of each
  // model assumed every root of a held cone its plan admits is stored. If
  // one keeps its NBA here, every other one keeps its NBA too in that model:
  // a member could otherwise store one and keep another, which the proof's
  // single reference order forbids (4.6(b)). Kept NBAs are the reference
  // itself.
  auto directIn = [&](const ObserverModel &model,
                      const DenseSet<uint64_t> &planned) {
    llvm::BitVector direct(rootList.size());
    for (auto [index, root] : llvm::enumerate(rootList))
      if (planned.contains(root) && !unsupported.test(index))
        direct.set(index);
    if (llvm::any_of(llvm::enumerate(rootList), [&](auto entry) {
          return planned.contains(entry.value()) &&
                 unsupported.test(entry.index()) &&
                 model.heldObserversOf.count(entry.value());
        }))
      for (auto [index, root] : llvm::enumerate(rootList))
        if (model.heldObserversOf.count(root))
          direct.reset(index);
    return direct;
  };
  llvm::BitVector openDirect =
      directIn(plan.readers.empty() ? *primary : real, plan.openRoots);
  llvm::BitVector closedDirect = directIn(real, plan.closedRoots);
  // A root stored early in only one state branches at each of its NBA
  // statements on the same guard. Without a guard use the full design's
  // plan, which holds in every state. Intersecting plans could split a
  // held cone.
  Value kernelContext;
  for (BlockArgument argument : entry.getArguments())
    if (isa<sim::ContextType>(argument.getType()))
      kernelContext = argument;
  if (!kernelContext || (!armingCounter && plan.readers.empty()))
    openDirect = closedDirect;
  llvm::BitVector gated = openDirect;
  gated ^= closedDirect;
  for (unsigned index = 0; index != rootList.size(); ++index)
    if (!openDirect.test(index) && !closedDirect.test(index))
      unsupported.set(index);
  // Each activation samples the guard once. A reader suspended before its
  // return, even at #0, still needs the old value (4.4.2.3, 4.4.2.4).
  Value open;
  if (gated.any()) {
    OpBuilder gateBuilder(activation->getTerminator());
    IntegerAttr id;
    int32_t all;
    if (plan.readers.empty()) {
      id = gateBuilder.getI64IntegerAttr(armingCounter.asArrayRef()[0]);
      all = armingCounter.asArrayRef()[1];
    } else {
      id = completionCounter(plan.readers);
      all = plan.readers.size();
    }
    Type count = gateBuilder.getI32Type();
    Value counter = sim::SimContextStorageOp::create(
        gateBuilder, location, sim::RefType::get(design.getContext(), count),
        kernelContext, id);
    Value reached =
        sim::SimRefLoadOp::create(gateBuilder, location, count, counter);
    Value total = arith::ConstantOp::create(gateBuilder, location,
                                            gateBuilder.getI32IntegerAttr(all));
    open = arith::CmpIOp::create(gateBuilder, location,
                                 arith::CmpIPredicate::eq, reached, total);
    gatedRoots += gated.count();
  }
  // Splits the block of `site` so that it runs only in the state in which
  // its root keeps its NBA; returns a builder for the block that runs in
  // the other state instead.
  auto splitOnGuard = [&](Operation *site, unsigned root) {
    Block *head = site->getBlock();
    Block *kept = head->splitBlock(site);
    Block *rest = kept->splitBlock(std::next(Block::iterator(site)));
    auto *direct = new Block;
    kernel.getBody().getBlocks().insert(Region::iterator(rest), direct);
    bool whenOpen = openDirect.test(root);
    OpBuilder branch = OpBuilder::atBlockEnd(head);
    cf::CondBranchOp::create(branch, site->getLoc(), open,
                             whenOpen ? direct : kept, ValueRange{},
                             whenOpen ? kept : direct, ValueRange{});
    branch.setInsertionPointToEnd(kept);
    cf::BranchOp::create(branch, site->getLoc(), rest);
    branch.setInsertionPointToEnd(direct);
    auto toRest = cf::BranchOp::create(branch, site->getLoc(), rest);
    branch.setInsertionPoint(toRest);
    return branch;
  };
  builder.setInsertionPoint(activation->getTerminator());
  for (auto &[index, snapshot] : snapshots) {
    Value base = snapshot.base;
    if (auto context = base.getDefiningOp<sim::SimContextStorageOp>())
      base = builder.clone(*context)->getResult(0);
    auto type = cast<sim::RefType>(base.getType());
    Value old = sim::SimRefLoadOp::create(builder, location,
                                          type.getElementType(), base);
    // The copy is never stored to, so a whole read of it is `old` of the same
    // activation. Only reads through views need the copy: a bytecode
    // activation allocates an automatic cell for it each time it runs
    // (two-tier B2 Q5).
    Value copy;
    for (auto &[read, chain] : snapshot.reads) {
      if (auto load = dyn_cast<sim::SimRefLoadOp>(read);
          load && chain.empty()) {
        // Every read's root reference has the type of `base`.
        assert(load.getType() == old.getType() && "snapshot read type");
        load.getResult().replaceAllUsesWith(old);
        load.erase();
        continue;
      }
      if (!copy)
        copy = sim::SimRefAllocOp::create(builder, location, type, old);
      OpBuilder viewBuilder(read);
      Value current = copy;
      for (Operation *view : llvm::reverse(chain)) {
        IRMapping mapping;
        mapping.map(cast<ViewLikeOpInterface>(view).getViewSource(), current);
        current = viewBuilder.clone(*view, mapping)->getResult(0);
      }
      read->setOperand(0, current);
    }
  }

  // Store at the NBA statements of every remaining root, or delay them.
  for (Block *block : blocks)
    for (const Event &event : events[block]) {
      if (event.kind != EventKind::Enqueue || unsupported.test(event.root) ||
          delayed.test(event.root))
        continue;
      auto enqueue = cast<sim::SimNBAEnqueueOp>(event.operation);
      bool both = !gated.test(event.root);
      OpBuilder storeBuilder =
          both ? OpBuilder(enqueue) : splitOnGuard(enqueue, event.root);
      auto store = sim::SimRefStoreOp::create(storeBuilder, enqueue.getLoc(),
                                              enqueue.getValue(),
                                              enqueue.getDestination());
      // The store performs the NBA update early (4.5, 10.4.2).
      schedule::set<schedule::Field::EvalNbaEquivalentStore>(
          store, storeBuilder.getUnitAttr());
      if (both)
        enqueue.erase();
      else if (openDirect.test(event.root))
        schedule::set<schedule::Field::PreArmingNba>(
            enqueue, storeBuilder.getUnitAttr());
      ++directSites;
    }
  delayed.reset(unsupported);
  if (delayed.any()) {
    // The slots live for one activation and start unset.
    builder.setInsertionPoint(activation->getTerminator());
    Type flagType = builder.getI1Type();
    auto flagReference = sim::RefType::get(builder.getContext(), flagType);
    Value unset = arith::ConstantOp::create(builder, location,
                                            builder.getBoolAttr(false));
    // Every path that ends the activation commits first, including the
    // blocks that splitting sites on the guard created.
    Block *commit = new Block;
    kernel.getBody().push_back(commit);
    SmallVector<Block *> ending;
    {
      SmallVector<Block *> pending{activation};
      DenseSet<Block *> seen;
      while (!pending.empty()) {
        Block *block = pending.pop_back_val();
        if (block == wait || block == commit || !seen.insert(block).second)
          continue;
        ending.push_back(block);
        for (Block *successor : block->getSuccessors())
          pending.push_back(successor);
      }
    }
    for (Block *block : ending)
      for (BlockOperand &successor : block->getTerminator()->getBlockOperands())
        if (successor.get() == wait)
          successor.set(commit);
    OpBuilder commitBuilder = OpBuilder::atBlockEnd(commit);
    for (DelayedSite &site : delays) {
      if (!delayed.test(site.root))
        continue;
      Location siteLocation = site.enqueue.getLoc();
      Value flag =
          sim::SimRefAllocOp::create(builder, location, flagReference, unset);
      llvm::MapVector<Value, Value> slots;
      auto capture = [&](Value value) {
        if (rematerializable(value) || slots.count(value))
          return;
        Value zero =
            *sim::materializeKnownZero(builder, location, value.getType());
        slots[value] = sim::SimRefAllocOp::create(
            builder, location,
            sim::RefType::get(builder.getContext(), value.getType()), zero);
      };
      capture(site.enqueue.getValue());
      for (Operation *view : site.chain)
        for (Value operand : view->getOperands())
          if (operand != cast<ViewLikeOpInterface>(view).getViewSource())
            capture(operand);
      bool both = !gated.test(site.root);
      {
        OpBuilder siteBuilder = both ? OpBuilder(site.enqueue)
                                     : splitOnGuard(site.enqueue, site.root);
        for (auto &[value, slot] : slots)
          sim::SimRefStoreOp::create(siteBuilder, siteLocation, value, slot);
        Value set = arith::ConstantOp::create(siteBuilder, siteLocation,
                                              siteBuilder.getBoolAttr(true));
        sim::SimRefStoreOp::create(siteBuilder, siteLocation, set, flag);
      }
      Block *apply = new Block, *next = new Block;
      kernel.getBody().push_back(apply);
      kernel.getBody().push_back(next);
      Value isSet = sim::SimRefLoadOp::create(commitBuilder, siteLocation,
                                              flagType, flag);
      cf::CondBranchOp::create(commitBuilder, siteLocation, isSet, apply, next);
      commitBuilder.setInsertionPointToEnd(apply);
      IRMapping mapping;
      for (auto &[value, slot] : slots)
        mapping.map(value,
                    sim::SimRefLoadOp::create(commitBuilder, siteLocation,
                                              value.getType(), slot));
      auto recreate = [&](Value value) {
        if (mapping.contains(value) || dominatesCommit(value))
          return;
        mapping.map(value,
                    commitBuilder.clone(*value.getDefiningOp())->getResult(0));
      };
      for (Operation *view : llvm::reverse(site.chain)) {
        for (Value operand : view->getOperands())
          recreate(operand);
        commitBuilder.clone(*view, mapping);
      }
      recreate(site.enqueue.getDestination());
      recreate(site.enqueue.getValue());
      auto store = sim::SimRefStoreOp::create(
          commitBuilder, siteLocation,
          mapping.lookupOrDefault(site.enqueue.getValue()),
          mapping.lookupOrDefault(site.enqueue.getDestination()));
      schedule::set<schedule::Field::EvalNbaEquivalentStore>(
          store, commitBuilder.getUnitAttr());
      cf::BranchOp::create(commitBuilder, siteLocation, next);
      commitBuilder.setInsertionPointToEnd(next);
      if (both)
        site.enqueue.erase();
      else if (openDirect.test(site.root))
        schedule::set<schedule::Field::PreArmingNba>(
            site.enqueue, commitBuilder.getUnitAttr());
      ++delayedSites;
    }
    cf::BranchOp::create(commitBuilder, location, wait);
  }
  for (unsigned index = 0; index != rootList.size(); ++index) {
    if (unsupported.test(index))
      ++retainedRoots;
    else {
      ++directRoots;
      if (snapshots.count(index))
        ++snapshotRoots;
      if (delayed.test(index))
        ++delayedRoots;
    }
  }
  if (report) {
    llvm::errs() << "talos clocked kernel: " << kernel.getSymName()
                 << " members=" << count << " eligible=" << rootList.size()
                 << " retained=" << unsupported.count()
                 << " snapshots=" << snapshots.size()
                 << " deferred=" << plan.deferred
                 << " delayed=" << delayed.count();
    if (gated.any())
      llvm::errs() << " gated=" << gated.count();
    llvm::errs() << " clock_reads=" << redirectedClockReads << '\n';
  }
}

void ClockedKernelFusion::buildKernels() {
  // Build each planned kernel.
  for (Plan &plan : plans) {
    buildKernel(plan);
    if (hasFailed())
      return;
  }
}

} // namespace talos
