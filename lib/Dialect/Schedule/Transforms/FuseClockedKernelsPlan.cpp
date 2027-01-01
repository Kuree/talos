//===- FuseClockedKernelsPlan.cpp - Clocked kernel plans ------------------===//
//
// ClockedKernelFusion's plans: for each group of clocked members, whether one
// kernel may run them and which NBA roots it may store directly, immediately or
// deferred to the end of Active (PostKernelAnalysis), the order of the
// members and the reset layout their reset arms suggest.
//
//===----------------------------------------------------------------------===//

#include "ClockedKernelFusion.h"

#include "ComputeFusion.h"
#include "talos/Analysis/ActivationMemoryAnalysis.h"
#include "talos/Analysis/ActivationPhaseAnalysis.h"
#include "talos/Analysis/ClockInferenceAnalysis.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/Support/raw_ostream.h"

#include <queue>

#include <functional>

using namespace mlir;

namespace talos {

namespace {

using analysis::ActivationMemoryAnalysis;

/// Whether a block's activations may run, a root may change, or a process or
/// task may start or return after a deferred kernel within its phase, before
/// that phase's NBA region.
class AfterState final : public AnalysisState {
public:
  using AnalysisState::AnalysisState;
  ChangeResult set() {
    if (after)
      return ChangeResult::NoChange;
    after = true;
    return ChangeResult::Change;
  }
  void print(raw_ostream &os) const override { os << after; }
  bool after = false;
};

/// A root changed after the kernel; `anyRoot` stands for an unresolved one.
class AfterRoot final
    : public GenericLatticeAnchorBase<AfterRoot,
                                      std::pair<uint64_t, Operation *>> {
public:
  using Base::Base;
  static constexpr uint64_t anyRoot = ~uint64_t{0};
  Location getLoc() const override { return getValue().second->getLoc(); }
  void print(raw_ostream &os) const override {
    os << "change after kernel of root " << getValue().first;
  }
};

/// The start (0) or the return (1) of a process or task.
class AfterEntry final
    : public GenericLatticeAnchorBase<AfterEntry,
                                      std::pair<Operation *, unsigned>> {
public:
  using Base::Base;
  Location getLoc() const override { return getValue().first->getLoc(); }
  void print(raw_ostream &os) const override {
    os << (getValue().second ? "return" : "start") << " after kernel";
  }
};

/// A deferred kernel runs last among ordinary Active events (IEEE 1800-2023
/// 4.4.2.3, 4.5, 4.7). Within its phase, what may run
/// after it is what updates made after it wake: its own blocking writes and
/// direct stores, and transitively the blocking writes and event triggers of
/// every activation they wake. NBAs land in the next phase and positive delays
/// in a later slot. Other kernels of the phase are deferred as well, so they
/// may run after it. Zero and variable delays, waits on unresolved roots and
/// waits this analysis does not model are conservatively after it.
class PostKernelAnalysis final : public DataFlowAnalysis {
public:
  using BlockInfo = analysis::ActivationPhaseAnalysis::BlockInfo;
  struct Config {
    Operation *design;
    const analysis::ActivationPhaseAnalysis &phases;
    analysis::ActivationPhaseAnalysis::Phases kernel;
    sim::SimFuncOp rootInitializer;
    /// The kernel's members, which are the kernel itself.
    DenseSet<Operation *> members;
    /// Waits of other kernels' members.
    DenseSet<Operation *> otherKernelWaits;
    /// Roots the kernel itself may change in its phase.
    SmallVector<uint64_t> changed;
    /// Blocks that never run in a later time slot of the kernel's edge, and
    /// whether they also never run with it in the time-zero slot.
    const DenseSet<Block *> *otherSlotBlocks = nullptr;
    bool otherSlotAtZero = false;
  };
  PostKernelAnalysis(DataFlowSolver &solver, const Config &config)
      : DataFlowAnalysis(solver), config(config) {
    registerAnchorKind<AfterRoot>();
    registerAnchorKind<AfterEntry>();
  }
  LogicalResult initialize(Operation *) override {
    for (uint64_t root : config.changed)
      mark(rootState(root));
    for (auto &[block, info] : config.phases.getBlockInfos()) {
      // Any event may evaluate a condition again after the kernel.
      for (uint64_t root : info.eventWakes)
        mark(rootState(root));
      visitBlock(block, info);
    }
    return success();
  }
  LogicalResult visit(ProgramPoint *point) override {
    if (!point->isBlockStart())
      return success();
    if (const BlockInfo *info = config.phases.getBlockInfo(point->getBlock()))
      visitBlock(point->getBlock(), *info);
    return success();
  }
  /// Whether `block`'s activations may run after the kernel.
  static bool isAfter(DataFlowSolver &solver, Block *block) {
    const auto *state =
        solver.lookupState<AfterState>(solver.getProgramPointBefore(block));
    return state && state->after;
  }

private:
  /// A block's activations run after the kernel if its entry or some
  /// executable edge into it does; then its starts, returns and the blocking
  /// writes and event triggers of its fragment, including the summaries of
  /// what it calls, wake what they reach in the same phase.
  void visitBlock(Block *block, const BlockInfo &info) {
    auto function = cast<sim::SimFuncOp>(block->getParentOp());
    if (config.members.contains(function))
      return;
    ProgramPoint *point = getProgramPointBefore(block);
    bool after = false;
    if (block->isEntryBlock())
      after = entryAfter(function, block, point);
    else
      for (Block *predecessor : info.predecessors)
        after = after || transfer(predecessor, block, point);
    auto *state = getOrCreate<AfterState>(point);
    if (after)
      mark(state);
    if (!state->after)
      return;
    for (Operation *callee : info.spawns)
      mark(entryState(callee, /*returns=*/false));
    for (Operation *callee : info.taskCalls)
      mark(entryState(callee, /*returns=*/false));
    if (info.isReturn)
      mark(entryState(function, /*returns=*/true));
    if (info.hasEffects)
      for (uint64_t root : info.wakes)
        mark(rootState(root));
  }

  bool entryAfter(sim::SimFuncOp function, Block *block, ProgramPoint *point) {
    // Plain functions run inside their callers, whose fragments carry their
    // effects; static initialization precedes every slot.
    if (function == config.rootInitializer ||
        function.getEntryKind() == sim::EntryKind::Function)
      return false;
    if (!config.phases.isModeledStart(function.getSymNameAttr()))
      return config.phases.getPhases(block).meets(config.kernel);
    return getOrCreateFor<AfterState>(
               point, getLatticeAnchor<AfterEntry>(
                          std::make_pair(function.getOperation(), 0u)))
        ->after;
  }

  /// Whether `predecessor`'s terminator enters `block` after the kernel.
  bool transfer(Block *predecessor, Block *block, ProgramPoint *point) {
    const BlockInfo &from = *config.phases.getBlockInfo(predecessor);
    using Transfer = BlockInfo::Transfer;
    if (from.transfer == Transfer::Plain ||
        (from.transfer == Transfer::TaskCall && !from.calleeSuspends))
      return getOrCreateFor<AfterState>(point,
                                        getProgramPointBefore(predecessor))
          ->after;
    if (from.transfer == Transfer::TaskCall)
      return !from.callee || getOrCreateFor<AfterState>(
                                 point, getLatticeAnchor<AfterEntry>(
                                            std::make_pair(from.callee, 1u)))
                                 ->after;
    analysis::ActivationPhaseAnalysis::Phases at =
        config.phases.getPhases(block);
    if (config.otherSlotBlocks && config.otherSlotBlocks->contains(block)) {
      at.later = 0;
      if (config.otherSlotAtZero)
        at.zero = 0;
    }
    if (!at.meets(config.kernel))
      return false;
    if (config.otherKernelWaits.contains(from.terminator))
      return true;
    switch (from.transfer) {
    case Transfer::Positive:
    case Transfer::Forever:
      return false;
    case Transfer::Zero:
    case Transfer::Variable:
    case Transfer::Unknown:
      return true;
    case Transfer::Watch:
    case Transfer::Event: {
      bool woken = changedFor(point, AfterRoot::anyRoot);
      for (uint64_t root : from.watched)
        woken = woken || changedFor(point, root);
      return woken;
    }
    case Transfer::Plain:
    case Transfer::TaskCall:
      break;
    }
    llvm_unreachable("handled above");
  }

  void mark(AfterState *state) { propagateIfChanged(state, state->set()); }
  AfterState *rootState(uint64_t root) {
    return getOrCreate<AfterState>(
        getLatticeAnchor<AfterRoot>(std::make_pair(root, config.design)));
  }
  AfterState *entryState(Operation *function, bool returns) {
    return getOrCreate<AfterState>(getLatticeAnchor<AfterEntry>(
        std::make_pair(function, unsigned{returns})));
  }
  bool changedFor(ProgramPoint *point, uint64_t root) {
    return getOrCreateFor<AfterState>(
               point,
               getLatticeAnchor<AfterRoot>(std::make_pair(root, config.design)))
        ->after;
  }
  const Config &config;
};

} // namespace

void ClockedKernelFusion::planKernel(
    const GroupKey &key, std::vector<Member> &members,
    const DenseSet<const std::vector<Member> *> &deferrable) {
  uint64_t classRoot = key.first;
  bool multiEvent = bool(members.front().eventSignature);
  // A member that accesses any root of its clock class could observe a
  // copy that has not run yet when the kernel starts. It stays a process of
  // its own, which the root planning below treats like any non-member.
  {
    DenseSet<uint64_t> aliasRoots{classRoot};
    if (auto found = classMembers.find(classRoot); found != classMembers.end())
      aliasRoots.insert(found->second.begin(), found->second.end());
    for (const Member &member : members) {
      aliasRoots.insert(member.clock);
      aliasRoots.insert(member.clockChain.begin(), member.clockChain.end());
    }
    DenseSet<uint64_t> triggerRoots(aliasRoots);
    for (const Member &member : members)
      for (uint64_t root : member.eventRoots) {
        uint64_t origin = classes.find(root);
        triggerRoots.insert(root);
        triggerRoots.insert(origin);
        if (auto found = classMembers.find(origin); found != classMembers.end())
          triggerRoots.insert(found->second.begin(), found->second.end());
      }
    auto isAlias = [&](uint64_t root) { return aliasRoots.contains(root); };
    // A member that only reads its own watched clock can join: in the
    // reference algorithm it runs after that copy's update event, when the
    // copy equals the class source (23.3.3, 4.9.1), and the source is
    // current whenever the kernel runs because every copy wakes on it. The
    // kernel therefore redirects those reads to the source root (below).
    // Writes, reads of other aliases, complemented chains, opaque reads and
    // a source of another type keep the member a process of its own.
    auto source = [&](uint64_t root) {
      const auto &copies = phases->getCopies();
      for (auto copy = copies.find(root); copy != copies.end();
           copy = copies.find(root))
        root = copy->second.source;
      return root;
    };
    auto clockAccess = [&](StringRef detail) {
      ++rejections["member accesses its clock"];
      if (report)
        ++rejections[("member accesses its clock: " + detail).str()];
      return true;
    };
    llvm::erase_if(members, [&](Member &member) {
      auto isTrigger = [&](uint64_t root) {
        return triggerRoots.contains(root);
      };
      if (llvm::any_of(member.writes, isTrigger) ||
          llvm::any_of(member.nbaWrites, isTrigger))
        return clockAccess("write");
      if (llvm::none_of(member.reads, isAlias))
        return false;
      if (llvm::any_of(member.reads, [&](uint64_t root) {
            return root != member.clock && isAlias(root);
          }))
        return clockAccess("read of another alias");
      if (member.opaqueClockRead)
        return clockAccess("opaque read");
      if (member.clockReads.empty())
        return clockAccess("no whole-root read");
      if (member.inverted)
        return clockAccess("complemented chain");
      // A copy is its source or, for a 2-state source feeding a 4-state
      // port, its exact widening (23.3.3; `logic.from_bits` maps 0/1 only).
      Type type = rootType(source(member.origin));
      if (!type || llvm::any_of(member.clockReads, [&](Operation *read) {
            Type produced = read->getResult(0).getType();
            return produced != type &&
                   !(type.isInteger(1) && isClockBit(produced) &&
                     !isa<IntegerType>(produced));
          }))
        return clockAccess("source type");
      member.redirectClockReads = true;
      return false;
    });
    if (members.empty())
      return;
  }
  DenseSet<StringAttr> memberNames;
  DenseSet<Operation *> memberFunctions;
  for (Member &member : members) {
    memberNames.insert(member.function.getSymNameAttr());
    memberFunctions.insert(member.function);
  }

  SmallVector<uint64_t> clockRoots{classRoot};
  if (auto found = classMembers.find(classRoot); found != classMembers.end())
    llvm::append_range(clockRoots, found->second);
  // Roots a net clock copy chain updates after its origin. They follow
  // their source; their own writers are the exclusive copies.
  DenseSet<uint64_t> netCopies;
  for (Member &member : members) {
    clockRoots.push_back(member.clock);
    llvm::append_range(clockRoots, member.clockChain);
    for (uint64_t root : member.eventRoots) {
      uint64_t origin = classes.find(root);
      clockRoots.push_back(root);
      clockRoots.push_back(origin);
      if (auto found = classMembers.find(origin); found != classMembers.end())
        llvm::append_range(clockRoots, found->second);
    }
    for (uint64_t root : member.clockChain)
      if (root != member.origin)
        netCopies.insert(root);
  }
  llvm::sort(clockRoots);
  clockRoots.erase(std::unique(clockRoots.begin(), clockRoots.end()),
                   clockRoots.end());
  // The phases in which this kernel's clock edges occur. Every alias in the
  // class changes in exactly the phases of the class root. A net copy can
  // additionally update at its own time-zero evaluation (4.9.1).
  Phases kernelPhases = phases->getChangePhases(classRoot);
  if (multiEvent)
    for (uint64_t root : clockRoots)
      kernelPhases = kernelPhases | phases->getChangePhases(root);
  if (!netCopies.empty()) {
    // Net copies are edge-equivalent only while each root changes at most
    // once per phase. A source that also changes at time zero can change a
    // copy twice in the phase of that evaluation (z, then its initial value,
    // then the new one), and a later copy, evaluated after both updates
    // (10.3.2, 4.7), may never see the middle value.
    PhaseSet sourceAtZero = 0;
    for (uint64_t root : clockRoots)
      if (!netCopies.contains(root))
        sourceAtZero |= phases->getChangePhases(root).zero;
    if (sourceAtZero) {
      reject("net clock source changes at time zero");
      return;
    }
    for (uint64_t root : clockRoots)
      kernelPhases = kernelPhases | phases->getChangePhases(root);
  }
  // The opposite-edge members of a class that changes at most once per
  // later slot never run in a later slot of this kernel, nor at time zero
  // when the class changes once in that slot too.
  const EdgeBodies *otherSlot = nullptr;
  bool otherSlotAtZero = false;
  sim::EdgeKind kernelEdge = groupEdge(key);
  SlotChanges changes = SlotChanges::Any;
  if (kernelEdge == sim::EdgeKind::Posedge ||
      kernelEdge == sim::EdgeKind::Negedge)
    changes = classSlotChanges(classRoot);
  if (changes != SlotChanges::Any) {
    otherSlotAtZero = changes == SlotChanges::Once;
    auto opposite = kernelEdge == sim::EdgeKind::Posedge
                        ? sim::EdgeKind::Negedge
                        : sim::EdgeKind::Posedge;
    if (auto found =
            edgeBodies.find({classRoot, static_cast<unsigned>(opposite)});
        found != edgeBodies.end())
      otherSlot = &found->second;
  }
  auto meetsPhases = [&](StringAttr function, uint32_t blockIndex,
                         Phases kernel) {
    Phases at = phases->getPhases(function, blockIndex);
    if (otherSlot && otherSlot->indices.contains({function, blockIndex})) {
      at.later = 0;
      if (otherSlotAtZero)
        at.zero = 0;
    }
    return at.meets(kernel);
  };
  auto meetsKernel = [&](StringAttr function, uint32_t blockIndex) {
    return meetsPhases(function, blockIndex, kernelPhases);
  };
  // The kernel's phases without time zero when its edge cannot occur then.
  // Change phases do not tell edges apart. If every time-zero write of the
  // class root (outside its declaration initializer) stores the same known
  // level the edge cannot end at, the root moves at most once, to that
  // level, and a posedge needs a final 1, x or z, a negedge a final 0, x or
  // z (Table 9-2). Writes inside calls, delayed NBAs, other writing
  // operations and unresolved targets keep time zero.
  Phases edgeKernelPhases = kernelPhases;
  if (kernelPhases.zero && !multiEvent && netCopies.empty() &&
      classRoot < ActivationMemoryAnalysis::netRootTag &&
      (kernelEdge == sim::EdgeKind::Posedge ||
       kernelEdge == sim::EdgeKind::Negedge) &&
      llvm::none_of(
          unknownWriters,
          [&](const Writer &write) {
            return phases->getPhases(write.function, write.block).zero != 0;
          })) {
    bool rising = kernelEdge == sim::EdgeKind::Posedge;
    DenseSet<StringAttr> scanned;
    bool quiet = true;
    for (const Writer &write : writers.lookup(classRoot)) {
      if (!quiet)
        break;
      if (write.function == rootInitializer.getSymNameAttr() ||
          !phases->getPhases(write.function, write.block).zero ||
          !scanned.insert(write.function).second)
        continue;
      auto function = symbols->lookup<sim::SimFuncOp>(write.function);
      if (!function) {
        quiet = false;
        break;
      }
      for (Block &block : function.getBody()) {
        if (!quiet || !phases->getPhases(&block).zero)
          continue;
        for (Operation &operation : block) {
          Value target, value;
          if (auto store = dyn_cast<sim::SimRefStoreOp>(&operation)) {
            target = store.getReference();
            value = store.getValue();
          } else if (auto enqueue =
                         dyn_cast<sim::SimNBAEnqueueOp>(&operation)) {
            target = enqueue.getDestination();
            value = enqueue.getDelay() ? Value() : enqueue.getValue();
          } else {
            // Any other write may be one of the class root, and so may a
            // task or process-control operation.
            if (isa<sim::SimTaskCallOp, sim::SimClassVirtualTaskCallOp,
                    sim::SimProcessControlOp, sim::SimControlBoundaryOp>(
                    operation)) {
              quiet = false;
              continue;
            }
            if (isSuspension(&operation) || isMemoryEffectFree(&operation))
              continue;
            auto effects = dyn_cast<MemoryEffectOpInterface>(&operation);
            if (!effects || effects.hasEffect<MemoryEffects::Write>() ||
                isa<CallOpInterface, sim::SimSpawnOp>(operation))
              quiet = false;
            continue;
          }
          std::optional<uint64_t> root = phases->getRoot(function, target);
          if (!root) {
            quiet = false;
            break;
          }
          if (*root != classRoot)
            continue;
          // A two-state clock takes a plain integer constant.
          APInt level;
          bool known = value && matchPattern(value, m_ConstantInt(&level));
          if (!known && value)
            if (auto constant =
                    value.getDefiningOp<sim::SimLogicConstantOp>()) {
              known = constant.getUnknown().isZero();
              level = constant.getValue();
            }
          if (!known || level.getBitWidth() != 1 || level.isOne() == rising) {
            quiet = false;
            break;
          }
        }
      }
    }
    if (quiet)
      edgeKernelPhases.zero = 0;
  }

  // The kernel must run at most once between NBA regions. A second run in
  // the same phase would read its own direct stores, where its NBAs would
  // still be pending (4.9.4).
  //
  // Immediate kernels run as soon as an edge wakes them (4.7). A process
  // waiting on an event is scheduled once when it occurs (4.5, 9.4.2), so
  // each phase may see clock changes from at most one atomic source:
  //   - the NBA region before it. Its updates, delayed ones included, are
  //     all processed before the evaluations they cause (4.5, 10.4.2);
  //   - one activation of a periodic process, which suspends only on
  //     positive constant delays and so runs at most once per slot
  //     (9.4.1). A resumable named-block exit (9.6.2) or a process-control
  //     operation (9.7) is a suspension too, so `disable` and handles from
  //     other processes cannot restart such a process within a slot.
  // Copies follow their source (23.3.3). A net copy's time-zero evaluation
  // (4.9.1) moves it once from z to its source's value, and later updates
  // track single source changes, so a phase still sees at most one edge of
  // each direction on every root of the class.
  // A multi-edge control can be triggered by independent Active events.
  // Keep its complete wait and defer the kernel until those events have
  // drained; the window proof below protects every watched input.
  bool singleClockSource = !multiEvent && [&] {
    DenseMap<std::pair<unsigned, unsigned>, StringAttr> sources;
    for (uint64_t root : clockRoots) {
      if (phases->getCopies().count(root) || netCopies.contains(root))
        continue;
      for (const Writer &write : writers.lookup(root)) {
        if (write.function == rootInitializer.getSymNameAttr())
          continue;
        if (write.kind == schedule::ComputeEffectKind::NBA)
          continue;
        if (!hasOnlyPositiveDelays(write.function)) {
          auto copy = phases->getClockCopies().find(root);
          if (copy == phases->getClockCopies().end() ||
              copy->second.process != write.function ||
              classSlotChanges(classes.find(copy->second.source)) !=
                  SlotChanges::Once)
            return false;
        }
        Phases at = phases->getPhases(write.function, write.block);
        for (auto [slot, set] : {std::pair{0u, at.zero}, {1u, at.later}})
          for (unsigned bit = 0; bit != 32; ++bit)
            if (set & (PhaseSet{1} << bit)) {
              auto [found, inserted] =
                  sources.try_emplace({slot, bit}, write.function);
              if (!inserted && found->second != write.function)
                return false;
            }
      }
    }
    return llvm::none_of(unknownWriters, [&](const Writer &write) {
      return write.kind != schedule::ComputeEffectKind::NBA &&
             meetsKernel(write.function, write.block);
    });
  }();

  // After ordinary Active readers, the kernel's wakes, other kernels,
  // Inactive resumptions and their wakes may follow (4.4.2.3, 4.5, 4.7).
  // Analyze the whole design only if deferral could store more roots.
  PostKernelAnalysis::Config windowConfig{design.getOperation(),
                                          *phases,
                                          kernelPhases,
                                          rootInitializer,
                                          memberFunctions,
                                          {},
                                          {}};
  if (otherSlot) {
    windowConfig.otherSlotBlocks = &otherSlot->blocks;
    windowConfig.otherSlotAtZero = otherSlotAtZero;
  }
  DataFlowSolver window(DataFlowConfig().setInterprocedural(false));
  auto isAfter = [&](StringAttr name, uint32_t index) {
    auto function = symbols->lookup<sim::SimFuncOp>(name);
    Block *block = function ? blockAt(function, index) : nullptr;
    if (!block)
      return true;
    return PostKernelAnalysis::isAfter(window, block);
  };
  auto changedIn = [&](DataFlowSolver &solver, uint64_t root) {
    for (uint64_t key : {root, AfterRoot::anyRoot}) {
      const auto *state =
          solver.lookupState<AfterState>(solver.getLatticeAnchor<AfterRoot>(
              std::make_pair(key, design.getOperation())));
      if (state && state->after)
        return true;
    }
    return false;
  };
  auto changedAfter = [&](uint64_t root) { return changedIn(window, root); };
  // Returns why this kernel cannot be deferred, or an empty string.
  auto analyzeDeferral =
      [&, &members = members](const ObserverModel &model) -> StringRef {
    // A phase can contain multiple Active passes (4.5). Conservatively
    // check both orders for a zero or variable delay in the phase. The
    // window below also covers work that follows the kernel.
    bool inactiveShared = false;
    for (auto &[block, info] : phases->getBlockInfos()) {
      using Transfer = analysis::ActivationPhaseAnalysis::BlockInfo::Transfer;
      if ((info.transfer != Transfer::Zero &&
           info.transfer != Transfer::Variable) ||
          memberFunctions.contains(block->getParentOp()))
        continue;
      auto delay = cast<sim::SimSuspendDelayOp>(info.terminator);
      inactiveShared |=
          phases->getPhases(delay.getContinuation()).meets(kernelPhases);
    }
    if (inactiveShared) {
      if (llvm::any_of(members, [](const Member &member) {
            return member.unresolvedRead;
          }))
        return "inactive event writes kernel input";
      // Without kernel updates, the window holds exactly what Inactive
      // events start or wake in the phase, plus what it cannot model.
      PostKernelAnalysis::Config inactiveConfig{design.getOperation(),
                                                *phases,
                                                kernelPhases,
                                                rootInitializer,
                                                memberFunctions,
                                                {},
                                                {}};
      if (otherSlot) {
        inactiveConfig.otherSlotBlocks = &otherSlot->blocks;
        inactiveConfig.otherSlotAtZero = otherSlotAtZero;
      }
      DataFlowSolver inactive(DataFlowConfig().setInterprocedural(false));
      inactive.load<PostKernelAnalysis>(inactiveConfig);
      if (failed(inactive.initializeAndRun(design)))
        return "post-kernel analysis";
      for (const Member &member : members)
        if (llvm::any_of(member.reads, [&](uint64_t root) {
              return changedIn(inactive, root);
            }))
          return "inactive event writes kernel input";
    }
    for (Operation *wait : memberWaits)
      if (!memberFunctions.contains(wait->getParentOfType<sim::SimFuncOp>()))
        windowConfig.otherKernelWaits.insert(wait);
    for (Member &member : members) {
      llvm::append_range(windowConfig.changed, member.writes);
      for (uint64_t root : member.nbaWrites)
        if (model.glitchInsensitive->contains(root))
          windowConfig.changed.push_back(root);
      if (member.unresolvedUpdate)
        windowConfig.changed.push_back(AfterRoot::anyRoot);
    }
    window.load<PostKernelAnalysis>(windowConfig);
    if (failed(window.initializeAndRun(design)))
      return "post-kernel analysis";
    // A clock change after a deferred kernel would run it again.
    if (llvm::any_of(clockRoots, changedAfter))
      return "clock changes after kernel";
    return {};
  };

  // The roots one kernel mode may store directly. `mayFollow` holds for
  // every activation that may run between the kernel and its NBA region.
  enum class Mode { Immediate, Deferred };
  // A kernel whose edge cannot occur at time zero runs in no time-zero
  // phase, so nothing there follows it or shares its NBA region.
  auto mayFollow = [&](Mode mode, StringAttr function, uint32_t block) {
    return mode == Mode::Deferred
               ? isAfter(function, block)
               : meetsPhases(function, block, edgeKernelPhases);
  };
  // Before the first direct store, a one-shot reader can be suspended
  // anywhere, including at #0. After it returns (9.2.1) only its ordinary
  // accesses disappear. Event-time reads, children, writer conflicts and
  // final procedures are checked in both states.
  auto planRoots = [&, &members = members](
                       ObserverModel &model, Mode mode,
                       llvm::StringMap<uint64_t> &reasons,
                       DenseSet<StringAttr> &trailing,
                       const DenseSet<StringAttr> *returned =
                           nullptr) -> std::optional<DenseSet<uint64_t>> {
    CombinationalFusionAnalysis &combinational = *model.combinational;
    const DenseSet<uint64_t> &glitchInsensitive = *model.glitchInsensitive;
    const DenseSet<uint64_t> &heldInsensitive = *model.heldInsensitive;
    auto &isTransparent = model.isTransparent;
    auto &exposureProcesses = model.exposureProcesses;
    auto &heldCones = model.heldCones;
    auto &heldObserversOf = model.heldObserversOf;
    auto &heldBlocks = model.heldBlocks;
    auto &fragmentsOf = model.fragmentsOf;
    auto &observedRootsBy = model.observedRootsBy;
    auto refuse = [&](StringRef reason) { ++reasons[reason]; };
    // Whether `root` may change, with an event, between the kernel and the
    // moment its NBAs would apply, or among them. The edge that starts the
    // kernel is before it, also for the other waits of that very root; an
    // alias of it changes later.
    // In a kernel with several events, such as posedge clk or posedge rst, the
    // clock counts as one that may follow, also for the edge of the clock: when
    // rst changes in the time slot of a clock edge, the NBA of clk lands after
    // a kernel that rst started and among its NBAs. The phases do not tell that
    // the two never share a slot, so @(posedge clk iff gate) keeps the NBA of
    // gate in such a design (9.4.2.3).
    auto landsWithNBAs = [&](const Writer &write) {
      if (write.kind == schedule::ComputeEffectKind::NBA)
        return write.deferred ||
               meetsPhases(write.function, write.block, edgeKernelPhases);
      // A deferred storage write may be a procedural specify-path NBA that
      // commits in any slot's NBA region (IEEE 1800-2023 10.4.2, 30.5).
      return write.deferred &&
             write.kind == schedule::ComputeEffectKind::Write;
    };
    bool unknownLands = llvm::any_of(unknownWriters, landsWithNBAs);
    auto eventMayFollow = [&](uint64_t root) {
      if (unknownLands)
        return true;
      if (auto found = writers.find(root);
          found != writers.end() && llvm::any_of(found->second, landsWithNBAs))
        return true;
      if (root == classRoot && !multiEvent)
        return false;
      return mode == Mode::Deferred
                 ? changedAfter(root)
                 : phases->getChangePhases(root).meets(edgeKernelPhases);
    };
    // (d) Accesses by activations that may follow the kernel.
    SmallVector<uint64_t> seeds(clockRoots);
    for (const FragmentAccesses &fragment : fragmentAccesses) {
      if (memberNames.contains(fragment.function) ||
          model.hasEnded(fragment.function))
        continue;
      // What a wait reads when its event happens (9.4.2.3) is read then, in
      // whatever phase its process began to wait.
      if ((!fragment.atEvent.empty() || fragment.unknownAtEvent) &&
          (fragment.unknownWatch ||
           llvm::any_of(fragment.watched, eventMayFollow))) {
        if (fragment.unknownAtEvent) {
          refuse("unknown event access");
          return std::nullopt;
        }
        llvm::append_range(seeds, fragment.atEvent);
      }
      if (!mayFollow(mode, fragment.function, fragment.block) ||
          isTransparent(fragment.function))
        continue;
      if (fragment.unknown) {
        refuse("unknown event access");
        return std::nullopt;
      }
      if (!returned || !returned->contains(fragment.function))
        llvm::append_range(seeds, fragment.accessed);
    }
    // An activation that may follow the kernel and end the simulation lets
    // final procedures read a direct store before its NBA would apply. So does
    // a condition that ends it when an event evaluates the condition.
    // Members cannot end it: body fusion admits no finish, fatal or stop.
    if (conditionEnds ||
        llvm::any_of(endingFragments, [&](const auto &fragment) {
          return !memberNames.contains(fragment.first) &&
                 fragment.first != rootInitializer.getSymNameAttr() &&
                 mayFollow(mode, fragment.first, fragment.second);
        })) {
      if (unknownFinalRead) {
        refuse("unknown final procedure access");
        return std::nullopt;
      }
      llvm::append_range(seeds, finalReads);
    }
    // A root is exposed when anything in its combinational cone is accessed
    // by such an activation, or feeds this kernel's clock.
    DataFlowSolver exposure;
    exposure.load<ConeAnalysis>(design.getOperation(), exposureProcesses, seeds,
                                ConeAnalysis::Direction::Sources);
    if (failed(exposure.initializeAndRun(design))) {
      refuse("exposure analysis");
      return std::nullopt;
    }
    auto isExposed = [&](uint64_t root) {
      return ConeAnalysis::contains(exposure, design.getOperation(), root);
    };
    // (b) Another NBA of the root that lands in the same NBA region would
    // now be applied after the store instead of before it (4.6(b)); a
    // delayed one may land in any region. A blocking write that may follow
    // the kernel would be overwritten by the NBA but not by the store.
    auto conflicts = [&](const Writer &write) {
      if (write.deferred)
        return true;
      if (write.kind == schedule::ComputeEffectKind::NBA)
        return meetsPhases(write.function, write.block, edgeKernelPhases);
      return mayFollow(mode, write.function, write.block);
    };
    DenseSet<uint64_t> eligible;
    // Roots only held-state observers see, decided after the others.
    SmallVector<uint64_t> heldPending;
    for (Member &member : members)
      for (uint64_t root : member.nbaWrites) {
        if (eligible.contains(root))
          continue;
        if (root >= ActivationMemoryAnalysis::netRootTag) {
          refuse("root net");
          continue;
        }
        // Nothing reads the root: unread-NBA elimination removes the update
        // entirely (4.3), which is better than a store.
        if (!unknownRead && !readRoots.contains(root)) {
          refuse("root unread");
          continue;
        }
        if (!glitchInsensitive.contains(root)) {
          if (!heldInsensitive.contains(root) || !heldObserversOf.count(root)) {
            refuse("root observed");
            if (report)
              ++observedRootsBy[combinational.getGlitchObserver(root)];
            continue;
          }
          heldPending.push_back(root);
        } else if (heldObserversOf.count(root)) {
          // Insensitive for its watchers, but a held-state observer reads
          // it: storing it early is visible to that observer whenever
          // another input wakes it before this NBA would apply.
          heldPending.push_back(root);
        }
        // An earlier kernel's proof keeps this member's NBAs late.
        if (heldObserversOf.count(root) &&
            llvm::any_of(writers.lookup(root), [&](const Writer &write) {
              return write.kind == schedule::ComputeEffectKind::NBA &&
                     memberNames.contains(write.function) &&
                     trailingWriters.contains(write.function);
            })) {
          refuse("root held-state observer");
          continue;
        }
        if (isExposed(root)) {
          refuse("root accessed by event activation");
          continue;
        }
        bool writersOk = true;
        for (const Writer &write : writers.lookup(root)) {
          if (write.function == rootInitializer.getSymNameAttr())
            continue;
          if (memberNames.contains(write.function))
            writersOk &= write.kind == schedule::ComputeEffectKind::NBA;
          else
            writersOk &= !conflicts(write);
        }
        writersOk &= llvm::none_of(unknownWriters, conflicts);
        if (!writersOk) {
          refuse("root writers");
          continue;
        }
        eligible.insert(root);
      }

    // A held-state observer sees the direct stores as one legal NBA region
    // when nothing else changes its cone in the kernel's slot (4.4, 4.7,
    // 10.4.2). In the reference, the members' NBAs are all pending until
    // the NBA region, which may apply every one of them before any
    // evaluation they cause (4.5, 4.7). Moving them into the kernel's
    // Active phase instead lets the observer evaluate once on those same
    // values, unless something else changes its cone in that phase, or lands
    // in the same NBA region in an order the members cannot precede. Then a
    // reference evaluation the observer must make on old values could be
    // lost, and with it what it holds, e.g. under an X/Z case selector
    // (12.5). So no clock of the kernel may feed the cone, and every write
    // to a cone root that can land with the kernel must be one of:
    //   - the root initializer, before any slot;
    //   - a transparent or held-state process, which changes only when
    //     its inputs do (the cone includes the inputs of those it reaches);
    //   - an immediate NBA of a member, stored directly together with that
    //     member's other NBAs into the cone;
    //   - an NBA a body of this clock edge executes in the kernel's phase.
    // Activations that read the observer's outputs see its inputs early, so
    // exposure follows held-state observers too.
    // No held-state observer of the cone may evaluate in the kernel's
    // phases, including its time-zero startup (9.2.2.2.2). A refused root
    // can refuse its member's other roots in turn, to a fixpoint.
    if (!heldPending.empty()) {
      DenseSet<uint64_t> clocks(clockRoots.begin(), clockRoots.end());
      // Whether `function`, an edge-triggered member or a writer that runs
      // in these phases only after this edge, may execute after every
      // member with the same effects (4.7): there it writes only by NBA and
      // reads no root anything writes otherwise there. Its own trigger has
      // already occurred, so its waits do not matter. Without this, a
      // blocking write it reads, or one it makes that a member reads, can
      // force it before a member, as the kernel's own order and values do.
      bool unknownBlocking = llvm::any_of(unknownWriters, [&](const Writer &w) {
        return w.kind != schedule::ComputeEffectKind::NBA &&
               (w.deferred ||
                meetsPhases(w.function, w.block, edgeKernelPhases));
      });
      DenseMap<uint64_t, bool> blockingWritten;
      auto writtenInPhase = [&](uint64_t root) {
        auto [found, inserted] = blockingWritten.try_emplace(root, false);
        if (inserted)
          found->second =
              llvm::any_of(writers.lookup(root), [&](const Writer &w) {
                return w.kind != schedule::ComputeEffectKind::NBA &&
                       w.function != rootInitializer.getSymNameAttr() &&
                       (w.deferred ||
                        meetsPhases(w.function, w.block, edgeKernelPhases));
              });
        return found->second;
      };
      DenseMap<StringAttr, bool> commuting;
      auto commutes = [&](StringAttr function) {
        if (auto found = commuting.find(function); found != commuting.end())
          return found->second;
        bool result = !unknownBlocking;
        for (schedule::ComputeFragmentAttr fragment :
             fragmentsOf.lookup(function)) {
          if (!result)
            break;
          if (!meetsPhases(function, fragment.getBlock(), edgeKernelPhases))
            continue;
          for (auto effect : fragment.getEffects()
                                 .getAsRange<schedule::ComputeEffectAttr>()) {
            auto kind = effect.getEffect();
            if (effect.getTarget() == schedule::ComputeTargetKind::Local ||
                kind == schedule::ComputeEffectKind::NBA ||
                kind == schedule::ComputeEffectKind::Watch)
              continue;
            if (kind != schedule::ComputeEffectKind::Read) {
              result = false;
              break;
            }
            std::optional<SmallVector<uint64_t>> roots =
                effectRoots(function, effect);
            if (!roots || llvm::any_of(*roots, writtenInPhase)) {
              result = false;
              break;
            }
          }
        }
        commuting[function] = result;
        return result;
      };
      // Whether no other process enqueues an NBA to a root `function` does
      // in the kernel's phases. Moving `function` after the members then
      // reorders no NBAs of one variable (4.6(b)).
      DenseMap<StringAttr, bool> owning;
      auto ownsItsNBAs = [&](StringAttr function) {
        if (auto found = owning.find(function); found != owning.end())
          return found->second;
        auto otherNBA = [&](const Writer &w) {
          return w.function != function &&
                 w.kind == schedule::ComputeEffectKind::NBA &&
                 (w.deferred ||
                  meetsPhases(w.function, w.block, edgeKernelPhases));
        };
        bool result = llvm::none_of(unknownWriters, otherNBA);
        for (schedule::ComputeFragmentAttr fragment :
             fragmentsOf.lookup(function)) {
          for (auto effect : fragment.getEffects()
                                 .getAsRange<schedule::ComputeEffectAttr>()) {
            if (!result)
              break;
            if (effect.getTarget() == schedule::ComputeTargetKind::Local ||
                effect.getEffect() != schedule::ComputeEffectKind::NBA)
              continue;
            std::optional<SmallVector<uint64_t>> roots =
                effectRoots(function, effect);
            result = roots && llvm::none_of(*roots, [&](uint64_t root) {
                       return llvm::any_of(writers.lookup(root), otherNBA);
                     });
          }
        }
        owning[function] = result;
        return result;
      };
      // A blocking write in the kernel's phase, or an NBA landing in it,
      // changes the cone where the observer must still see the members' old
      // values. An NBA executed in the kernel's phase lands in the members'
      // NBA region, performed in execution order (4.6(b)): one executed
      // before the members' edge, by the process causing it or before a
      // later edge in the phase, applies first, and the observer could
      // never see the members' new values with its old one. Only a process
      // that runs in these phases solely after this clock edge (9.4.2), as
      // the members do and in any order with them (4.7), may also follow
      // them: a body of this edge, or a multi-edge member whose other
      // events never occur in the kernel's phases. A storage root in the
      // class is an exact copy of it, so its edges are the class's. The same
      // root's NBA order is check (b)'s.
      const EdgeBodies *sameEdge = nullptr;
      bool directed = kernelEdge == sim::EdgeKind::Posedge ||
                      kernelEdge == sim::EdgeKind::Negedge;
      if (directed)
        if (auto found =
                edgeBodies.find({classRoot, static_cast<unsigned>(kernelEdge)});
            found != edgeBodies.end())
          sameEdge = &found->second;
      auto afterEdgeOnly = [&](const Writer &write) {
        if (sameEdge &&
            sameEdge->indices.contains({write.function, write.block}))
          return true;
        auto found = multiEdgeMembers.find(write.function);
        if (!directed || found == multiEdgeMembers.end() ||
            found->second.roots.size() != found->second.edges.size())
          return false;
        bool thisEdge = false;
        for (auto [root, edge] :
             llvm::zip_equal(found->second.roots, found->second.edges)) {
          if (root < ActivationMemoryAnalysis::netRootTag &&
              classes.find(root) == classRoot && edge == kernelEdge) {
            thisEdge = true;
            continue;
          }
          if (phases->getChangePhases(root).meets(edgeKernelPhases))
            return false;
        }
        return thisEdge;
      };
      // A writer another kernel stores a held-cone root for applies some
      // NBA early, so it cannot trail; one that trails is recorded, so that
      // its own kernel keeps those NBAs.
      auto landsWithKernel = [&](const Writer &write,
                                 DenseSet<StringAttr> *trailed = nullptr) {
        if (write.kind != schedule::ComputeEffectKind::NBA)
          return write.deferred ||
                 meetsPhases(write.function, write.block, edgeKernelPhases);
        if (write.deferred ||
            analysis::ActivationPhaseAnalysis::afterNBA(
                phases->getPhases(write.function, write.block))
                .meets(edgeKernelPhases))
          return true;
        if (!meetsPhases(write.function, write.block, edgeKernelPhases))
          return false;
        if (heldStorers.contains(write.function) || !afterEdgeOnly(write) ||
            !commutes(write.function) || !ownsItsNBAs(write.function))
          return true;
        if (trailed)
          trailed->insert(write.function);
        return false;
      };
      auto memberNBA = [&](const Writer &write) {
        return write.kind == schedule::ComputeEffectKind::NBA &&
               !write.deferred && memberNames.contains(write.function);
      };
      bool unknownLands =
          llvm::any_of(unknownWriters, [&](const Writer &write) {
            return landsWithKernel(write);
          });
      DenseMap<StringAttr, bool> quiet;
      DenseMap<StringAttr, DenseSet<StringAttr>> trailedBy;
      auto isQuiet = [&](StringAttr held) {
        if (auto found = quiet.find(held); found != quiet.end())
          return found->second;
        auto cone = heldCones.find(held);
        bool result =
            cone != heldCones.end() && !unknownLands &&
            llvm::none_of(
                cone->second.observers,
                [&](StringAttr observer) {
                  return llvm::any_of(
                      heldBlocks.lookup(observer), [&](uint32_t block) {
                        return meetsPhases(observer, block, edgeKernelPhases);
                      });
                }) &&
            llvm::none_of(cone->second.roots, [&](uint64_t root) {
              return clocks.contains(root) ||
                     llvm::any_of(
                         writers.lookup(root), [&](const Writer &write) {
                           return write.function !=
                                      rootInitializer.getSymNameAttr() &&
                                  !isTransparent(write.function) &&
                                  !heldBlocks.count(write.function) &&
                                  !memberNBA(write) &&
                                  landsWithKernel(write, &trailedBy[held]);
                         });
            });
        quiet[held] = result;
        return result;
      };
      // One reference order serves every observer: the kernel's order,
      // with every member keeping an NBA into a held-state observer's cone
      // moved after the members storing a root of such a cone. One process
      // executes its NBAs in statement order (4.6(a)) and they apply in that
      // order (4.6(b)), so no member may do both. A keeper must commute with
      // the phase and own its NBA roots, so that moving it after the others
      // changes neither its effects nor the order of any variable's NBAs.
      // Refusing a root can make its member a keeper, so iterate to a
      // fixpoint.
      for (bool changed = true; changed;) {
        changed = false;
        DenseSet<StringAttr> storers;
        for (auto &[root, list] : heldObserversOf)
          if (eligible.contains(root))
            for (const Writer &write : writers.lookup(root))
              if (memberNBA(write))
                storers.insert(write.function);
        auto trails = [&](const Writer &kept) {
          return !memberNBA(kept) ||
                 (!storers.contains(kept.function) && commutes(kept.function) &&
                  ownsItsNBAs(kept.function));
        };
        for (uint64_t root : heldPending) {
          if (!eligible.contains(root))
            continue;
          for (StringAttr held : heldObserversOf.lookup(root)) {
            if (isQuiet(held) &&
                llvm::all_of(
                    heldCones.find(held)->second.roots, [&](uint64_t other) {
                      return eligible.contains(other) ||
                             llvm::all_of(writers.lookup(other), trails);
                    }))
              continue;
            eligible.erase(root);
            refuse("root held-state observer");
            if (report)
              ++observedRootsBy[held];
            changed = true;
            break;
          }
        }
      }
      for (uint64_t root : heldPending)
        if (eligible.contains(root))
          for (StringAttr held : heldObserversOf.lookup(root))
            for (StringAttr writer : trailedBy.lookup(held))
              trailing.insert(writer);
    }

    return eligible;
  };

  // Prefer the immediate kernel, which needs no extra Inactive pass, unless
  // deferral stores more roots directly. Deferral only changes which
  // activations may follow the kernel, so it can add only roots the
  // immediate kernel refuses for them ((b), (d)), or rescue a clock that
  // could run an immediate kernel twice per phase.
  llvm::StringMap<uint64_t> immediateReasons, deferredReasons;
  DenseSet<StringAttr> immediateTrailing, deferredTrailing;
  std::optional<DenseSet<uint64_t>> immediate, deferred;
  if (readable)
    immediate.emplace();
  else if (singleClockSource)
    immediate = planRoots(*primary, Mode::Immediate, immediateReasons,
                          immediateTrailing);
  if (!readable && defer && deferrable.contains(&members) &&
      (!immediate ||
       immediateReasons.count("root accessed by event activation") ||
       immediateReasons.count("root writers"))) {
    // Both models must allow the kernel to run last in Active (4.7).
    StringRef blocker = analyzeDeferral(*primary);
    if (blocker.empty() && armed)
      blocker = analyzeDeferral(real);
    if (!blocker.empty())
      reject(("deferral: " + blocker).str());
    else
      deferred = planRoots(*primary, Mode::Deferred, deferredReasons,
                           deferredTrailing);
  }
  bool useDeferred =
      deferred && (!immediate || deferred->size() > immediate->size());
  if (!immediate && !deferred) {
    if (!singleClockSource)
      reject("clock source");
    for (llvm::StringMap<uint64_t> *reasons :
         {&immediateReasons, &deferredReasons})
      for (auto &[reason, total] : *reasons)
        rejections[reason] += total;
    return;
  }
  // Test the full design first: a deferred kernel may already avoid
  // every reader, in which case it needs no guard. Otherwise try the
  // narrowest proven window once more for the state after startup.
  Plan plan;
  std::optional<DenseSet<uint64_t>> steady;
  DenseSet<StringAttr> steadyTrailing;
  const auto &best = useDeferred ? *deferred : *immediate;
  const auto &reasons = deferred ? deferredReasons : immediateReasons;
  // A group of unconditional whole-variable writes can also pay for a
  // completion check when every root has a startup reader. Until all the
  // readers return the NBAs stay queued, even across #0 (4.4.2, 9.2.1).
  // A partial or conditional write can leave the queue in use even after
  // the guard opens, so only add a guard there to an existing kernel.
  auto writesWhole = [&](const Member &member) {
    if (member.bodyBlocks.size() != 1)
      return false;
    auto updates = member.body->getOps<sim::SimNBAEnqueueOp>();
    if (updates.empty())
      return false;
    auto facts = provenance->derive(member.function);
    return llvm::all_of(updates, [&](sim::SimNBAEnqueueOp update) {
      return !update.getDelay() &&
             wholeStorageRoot(update.getDestination(), facts).has_value();
    });
  };
  bool exists =
      !best.empty() ||
      (members.size() > 1 && (readable || llvm::all_of(members, writesWhole)));
  // Otherwise a deferred kernel for the guard alone must fuse several members
  // with several direct roots, or eliminate every NBA of a group that writes
  // unconditionally with at least one root per guarded reader.
  if ((exists || (!readable && deferred.has_value())) &&
      reasons.count("root accessed by event activation")) {
    Mode mode = deferred ? Mode::Deferred : Mode::Immediate;
    DenseSet<uint64_t> pending;
    for (Member &member : members)
      for (uint64_t root : member.nbaWrites)
        if (!best.contains(root))
          pending.insert(root);
    // Include indirect readers of combinational outputs. This cone only
    // selects guards to try. planRoots proves the result from scratch.
    DataFlowSolver cone;
    SmallVector<uint64_t> roots(pending.begin(), pending.end());
    bool indirect = !real.exposureProcesses.empty();
    if (indirect) {
      cone.load<ConeAnalysis>(design.getOperation(), real.exposureProcesses,
                              roots, ConeAnalysis::Direction::Readers);
      indirect = succeeded(cone.initializeAndRun(design));
    }
    auto seesPending = [&](uint64_t root) {
      return pending.contains(root) ||
             (indirect && ConeAnalysis::contains(cone, design, root));
    };
    DenseSet<StringAttr> checked, returned;
    for (const FragmentAccesses &fragment : fragmentAccesses) {
      StringAttr name = fragment.function;
      if (memberNames.contains(name) ||
          llvm::none_of(fragment.accessed, seesPending) ||
          !mayFollow(mode, name, fragment.block) ||
          !checked.insert(name).second || !isStartupReader(name))
        continue;
      returned.insert(name);
      plan.readers.push_back(symbols->lookup<sim::SimFuncOp>(name));
    }
    if (!returned.empty()) {
      llvm::StringMap<uint64_t> steadyReasons;
      // Use only one guard. Requiring both arming and completion could
      // hold up stores on an unrelated event that never happens. Prove the
      // new plan without assuming arming, and keep every old direct root.
      steady = planRoots(real, mode, steadyReasons, steadyTrailing, &returned);
      auto paysOff = [&]() {
        if (!steady || steady->size() <= best.size() ||
            !llvm::all_of(best, [&](uint64_t root) {
              return steady->contains(root);
            }))
          return false;
        if (exists)
          return true;
        if (members.size() > 1 && steady->size() >= 2)
          return true;
        if (steady->size() != pending.size() ||
            steady->size() < plan.readers.size() ||
            llvm::any_of(members, [](const Member &member) {
              return member.unresolvedUpdate;
            }))
          return false;
        return llvm::any_of(members, [&](const Member &member) {
          return !member.body->getOps<sim::SimNBAEnqueueOp>().empty();
        });
      };
      if (paysOff())
        useDeferred = deferred.has_value();
      else {
        plan.readers.clear();
        steady.reset();
      }
    }
  }
  for (auto &[reason, total] : useDeferred ? deferredReasons : immediateReasons)
    rejections[reason] += total;
  auto recordHeldProof = [&](ObserverModel &model,
                             const DenseSet<uint64_t> &roots,
                             const DenseSet<StringAttr> &trailing) {
    for (StringAttr writer : trailing)
      trailingWriters.insert(writer);
    for (uint64_t root : roots)
      if (model.heldObserversOf.count(root))
        for (const Writer &write : writers.lookup(root))
          if (write.kind == schedule::ComputeEffectKind::NBA &&
              memberNames.contains(write.function))
            heldStorers.insert(write.function);
  };
  DenseSet<uint64_t> openRoots =
      std::move(useDeferred ? *deferred : *immediate);
  recordHeldProof(*primary, openRoots,
                  useDeferred ? deferredTrailing : immediateTrailing);
  // Before the guard opens, the design as it is decides which roots the
  // kernel stores directly, in the same mode (see ObserverModel).
  DenseSet<uint64_t> closedRoots = openRoots;
  if (armed) {
    llvm::StringMap<uint64_t> unarmedReasons;
    DenseSet<StringAttr> unarmedTrailing;
    std::optional<DenseSet<uint64_t>> unarmed =
        planRoots(real, useDeferred ? Mode::Deferred : Mode::Immediate,
                  unarmedReasons, unarmedTrailing);
    closedRoots = unarmed ? std::move(*unarmed) : DenseSet<uint64_t>();
    recordHeldProof(real, closedRoots, unarmedTrailing);
  }
  if (steady) {
    openRoots = std::move(*steady);
    recordHeldProof(real, openRoots, steadyTrailing);
  }
  DenseSet<uint64_t> eligibleRoots = openRoots;
  eligibleRoots.insert(closedRoots.begin(), closedRoots.end());

  // Kernel order: readers of an eligible root before its NBA writers;
  // otherwise keep the existing schedule order, including between writers
  // and readers of immediate stores.
  size_t count = members.size();
  llvm::sort(members, [](const Member &lhs, const Member &rhs) {
    return lhs.order < rhs.order;
  });
  SmallVector<SmallVector<unsigned>> successors(count);
  SmallVector<unsigned> indegree(count, 0);
  {
    DenseMap<uint64_t, SmallVector<unsigned>> readersOf, nbaWritersOf,
        writersOf;
    for (auto [index, member] : llvm::enumerate(members)) {
      for (uint64_t root : member.reads)
        readersOf[root].push_back(index);
      for (uint64_t root : member.nbaWrites)
        if (eligibleRoots.contains(root))
          nbaWritersOf[root].push_back(index);
      for (uint64_t root : member.writes)
        writersOf[root].push_back(index);
    }
    llvm::DenseSet<std::pair<unsigned, unsigned>> edges;
    auto addEdge = [&](unsigned from, unsigned to) {
      if (from != to && edges.insert({from, to}).second) {
        successors[from].push_back(to);
        ++indegree[to];
      }
    };
    for (auto &[root, nbaWriters] : nbaWritersOf)
      for (unsigned reader : readersOf.lookup(root))
        for (unsigned writer : nbaWriters)
          addEdge(reader, writer);
    for (auto &[root, immediate] : writersOf) {
      SmallVector<unsigned> touching(immediate.begin(), immediate.end());
      llvm::append_range(touching, readersOf.lookup(root));
      llvm::sort(touching);
      touching.erase(std::unique(touching.begin(), touching.end()),
                     touching.end());
      for (unsigned writer : immediate)
        for (unsigned other : touching)
          if (writer < other)
            addEdge(writer, other);
          else if (other < writer)
            addEdge(other, writer);
    }
  }
  SmallVector<unsigned> sequence;
  {
    std::priority_queue<unsigned, std::vector<unsigned>, std::greater<unsigned>>
        ready;
    SmallVector<bool> done(count, false);
    for (unsigned index = 0; index != count; ++index)
      if (indegree[index] == 0)
        ready.push(index);
    while (sequence.size() != count) {
      if (ready.empty()) {
        // A cycle: take the earliest remaining member. Its late reads are
        // resolved by snapshots or retained NBAs below.
        for (unsigned index = 0; index != count; ++index)
          if (!done[index]) {
            ready.push(index);
            indegree[index] = 0;
            break;
          }
      }
      unsigned next = ready.top();
      ready.pop();
      if (done[next])
        continue;
      done[next] = true;
      sequence.push_back(next);
      for (unsigned successor : successors[next])
        if (!done[successor] && --indegree[successor] == 0)
          ready.push(successor);
    }
  }

  // Choose the clock root most members already wait on.
  DenseMap<uint64_t, unsigned> clockVotes;
  for (Member &member : members)
    ++clockVotes[member.clock];
  unsigned waitMember = 0;
  for (auto [index, member] : llvm::enumerate(members))
    if (clockVotes[member.clock] > clockVotes[members[waitMember].clock] ||
        (clockVotes[member.clock] == clockVotes[members[waitMember].clock] &&
         member.clock < members[waitMember].clock))
      waitMember = index;
  // The kernel exists to store NBAs directly; without an eligible root the
  // existing per-instance process fusion is left in place.
  if (eligibleRoots.empty() && (!readable || members.size() < 2))
    return;

  plan.key = key;
  plan.members = &members;
  plan.eligibleRoots = std::move(eligibleRoots);
  plan.openRoots = std::move(openRoots);
  plan.closedRoots = std::move(closedRoots);
  plan.deferred = useDeferred;
  plan.afterTimeZero = !edgeKernelPhases.zero;
  plan.sequence = std::move(sequence);
  plan.waitMember = waitMember;
  if (failed(planCaptures(plan))) {
    reject("incompatible captures");
    return;
  }
  plans.push_back(std::move(plan));
}

LogicalResult ClockedKernelFusion::planCaptures(Plan &plan) {
  DenseMap<Value, unsigned> operandIndices;
  plan.insertionSpawn = plan.members->front().spawn;
  for (Member &member : *plan.members) {
    if (plan.insertionSpawn->isBeforeInBlock(member.spawn))
      plan.insertionSpawn = member.spawn;
    Block &entry = member.function.getBody().front();
    member.fusedArguments.clear();
    for (auto [argument, operand] :
         llvm::zip_equal(entry.getArguments(), member.spawn.getOperands())) {
      DictionaryAttr attrs =
          member.function.getArgAttrDict(argument.getArgNumber());
      auto [found, inserted] =
          operandIndices.try_emplace(operand, plan.operands.size());
      if (inserted) {
        plan.operands.push_back(operand);
        plan.inputTypes.push_back(argument.getType());
        plan.argumentAttrs.push_back(attrs);
      } else if (plan.inputTypes[found->second] != argument.getType() ||
                 plan.argumentAttrs[found->second] != attrs) {
        return failure();
      }
      member.fusedArguments.push_back(found->second);
    }
  }
  return success();
}

// Processes that wait for the same events share one wait and keep every NBA.
// Running them back to back is one of the orders the standard allows, whatever
// the rest of the design does (IEEE 1800-2023):
//   - Each is an always procedure of the Active region with one wait, reached
//     without an effect, so all of them arm at the start and again after each
//     activation. Their start has no fixed order with other procedures (4.7).
//   - The waits watch the same bits for the same edges. An update that makes
//     one of them occur makes all occur (4.5, 9.4.2), any event of the list
//     resumes a wait once (9.4.2.1), and a second event before the kernel runs
//     finds none of them waiting. Copies of a clock do not count as the same
//     bits: a force (10.6.2) or a foreign write can change one of them alone.
//   - The resumed processes are Active events, taken in any order (4.4.2.2,
//     4.7). Between two of them nothing has to run: no member suspends, so an
//     event that another process makes meanwhile has no fixed place among them.
//   - A member only reads the design and captures NBAs. The value and the
//     target are evaluated there (4.9.4, 10.4.2) and the update comes in a
//     later region (4.4.2.4), so no member sees another one's work and none can
//     be seen half done. NBAs stay queued in execution order (4.6 b).
//   - Force, release, procedural assign and DPI code act on the variables and
//     nets, which every read and every queued update still goes through (10.6).
//   - Nothing can name a member: no handle of its process exists, it makes
//     none, and it contains no block, task or thread that disable or process
//     control could reach (9.6.2, 9.7). It draws no random number, and the
//     seeds of all other processes are reserved in source order (18.14.1).
void ClockedKernelFusion::planSharedWaits() {
  DenseSet<Operation *> planned;
  for (const Plan &plan : plans)
    for (const Member &member : *plan.members)
      planned.insert(member.function);
  for (Member &member : waitCandidates)
    if (!planned.contains(member.function))
      waitGroups[member.waitEvents].push_back(std::move(member));
  waitCandidates.clear();
  for (auto &[events, members] : waitGroups) {
    if (members.size() < 2)
      continue;
    // Keep the existing schedule order, also for NBAs to one variable.
    llvm::stable_sort(members, [](const Member &lhs, const Member &rhs) {
      return lhs.order < rhs.order;
    });
    Plan plan;
    plan.key = {members.front().clock, 0};
    plan.members = &members;
    plan.sequence = llvm::to_vector(llvm::seq<unsigned>(0, members.size()));
    plan.sharedWait = true;
    if (failed(planCaptures(plan))) {
      reject("incompatible captures");
      continue;
    }
    plans.push_back(std::move(plan));
  }
}

void ClockedKernelFusion::planKernels() {
  // Plan every kernel on the unmodified design: the analyses of the earlier
  // phases describe the original processes and graph, which materialization
  // erases.
  // Deferral takes a whole-design analysis per kernel, and only a large kernel
  // repays it with more direct stores. A design with a clock class per instance
  // would otherwise make this pass quadratic.
  constexpr size_t maximumDeferralAnalyses = 16;
  SmallVector<const std::vector<Member> *> largestGroups;
  for (auto &[key, members] : groups)
    largestGroups.push_back(&members);
  llvm::stable_sort(largestGroups, [](const auto *lhs, const auto *rhs) {
    return lhs->size() > rhs->size();
  });
  if (largestGroups.size() > maximumDeferralAnalyses)
    largestGroups.truncate(maximumDeferralAnalyses);
  DenseSet<const std::vector<Member> *> deferrable(largestGroups.begin(),
                                                   largestGroups.end());
  for (auto &[key, members] : groups)
    planKernel(key, members, deferrable);
}

void ClockedKernelFusion::recordResetLayout() {
  if (!plans.empty() && !readable)
    resetLayout.record(
        design,
        [&](uint64_t root) {
          auto entries = writers.find(root);
          return entries != writers.end() &&
                 llvm::any_of(entries->second, [&](const Writer &writer) {
                   auto function =
                       symbols->lookup<sim::SimFuncOp>(writer.function);
                   return function &&
                          function.getEntryKind() == sim::EntryKind::Always &&
                          hasOnlyPositiveDelays(writer.function) &&
                          function
                              .walk([](sim::SimSuspendDelayOp) {
                                return WalkResult::interrupt();
                              })
                              .wasInterrupted();
                 });
        },
        report);
}

} // namespace talos
