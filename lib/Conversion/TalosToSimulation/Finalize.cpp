//===- Finalize.cpp - Verify the executable simulation boundary ---------===//

#include "Detail.h"
#include "UnitLoweringInputs.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Conversion/SimulationToSchedule.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"
#include "talos/Frontend/UPF.h"

#include "talos/Conversion/TalosToSimulation.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationResources.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"
#include "talos/Transforms/Passes.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/Math/IR/Math.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/Threading.h"
#include "mlir/Pass/PassManager.h"
#include "mlir/Pass/PassOptions.h"
#include "mlir/Pass/PassRegistry.h"
#include "mlir/Transforms/Passes.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/StringSet.h"

#include <memory>
#include <set>
#include <string>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMFINALIZEPASS
#define GEN_PASS_DEF_TALOSSIMINSTRUMENTVPIFRAMESPASS
#define GEN_PASS_DEF_TALOSSIMMATERIALIZEVPICLASSDISPATCHPASS
#define GEN_PASS_DEF_TALOSSIMPRUNEUNUSEDINITIALIZATIONBINDINGSPASS
#include "talos/Conversion/Passes.h.inc"

namespace {

using namespace talos::simlowering;

// Capture the actual typed dispatch contract before executable devirtualization
// or inlining replaces executable call operations. Source calls keep symbolic
// class/method identity; the encoder derives concrete targets independently.
struct TalosSimMaterializeVPIClassDispatchPass
    : impl::TalosSimMaterializeVPIClassDispatchPassBase<
          TalosSimMaterializeVPIClassDispatchPass> {
  using Base::Base;

  void runOnOperation() override {
    auto design = getOperation();
    llvm::DenseMap<Attribute, sim::SimVPIClassCallDispatchOp> inventory;
    for (auto declaration :
         design.getBody().front().getOps<sim::SimVPIClassCallDispatchOp>())
      if (!inventory.try_emplace(declaration.getCallAttr(), declaration)
               .second) {
        declaration.emitOpError("duplicates a class call dispatch contract");
        return signalPassFailure();
      }
    OpBuilder builder(design.getContext());
    builder.setInsertionPointToEnd(&design.getBody().front());
    bool invalid = false;
    SmallVector<Operation *> calls;
    design.walk([&](Operation *operation) {
      if (isa<sim::SimClassVirtualCallOp, sim::SimClassVirtualTaskCallOp>(
              operation) &&
          sim::has<sim::metadata::VpiCallSite>(operation))
        calls.push_back(operation);
    });
    for (Operation *operation : calls) {
      auto source = sim::get<sim::metadata::VpiCallSite>(operation);
      Value receiver;
      FlatSymbolRefAttr method;
      if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(operation)) {
        receiver = call.getReceiver();
        method = call.getMethodAttr();
      } else if (auto call =
                     dyn_cast<sim::SimClassVirtualTaskCallOp>(operation)) {
        receiver = call.getReceiver();
        method = call.getMethodAttr();
      } else {
        continue;
      }
      Type type = receiver.getType();
      if (auto found = inventory.find(source); found != inventory.end()) {
        if (found->second.getReceiverType() != type ||
            found->second.getMethodAttr() != method) {
          operation->emitOpError(
              "cloned source call has conflicting class dispatch contracts");
          invalid = true;
        }
        continue;
      }
      auto declaration = sim::SimVPIClassCallDispatchOp::create(
          builder, operation->getLoc(), source, TypeAttr::get(type), method);
      inventory.try_emplace(source, declaration);
    }
    if (invalid)
      signalPassFailure();
  }
};

// Keep reflected zero-time activations explicit when a callee disables an
// older named-block activation. The final result is compiler control state,
// not an SV value: zero denotes normal return and a positive ID denotes the
// exact dynamic control activation already unwound by the runtime.
static LogicalResult propagateVPIControlEscapes(sim::SimDesignOp design) {
  using Targets = std::set<uint64_t>;
  llvm::StringMap<sim::SimFuncOp> functions;
  llvm::StringMap<sim::SimClassMethodDeclOp> methods;
  DenseMap<Operation *, Targets> targets;
  DenseMap<uint64_t, SmallVector<sim::SimClassMethodDeclOp>> families;
  SmallVector<Operation *> calls;
  for (auto function : design.getOps<sim::SimFuncOp>()) {
    functions[function.getSymName()] = function;
    function.walk([&](sim::SimControlNonlocalExitOp exit) {
      if (function.getEntryKind() == sim::EntryKind::Function)
        targets[function].insert(exit.getTargetId());
    });
  }
  for (auto method : design.getOps<sim::SimClassMethodDeclOp>()) {
    methods[method.getSymName()] = method;
    if (!method.getIsTask() && method.getSignatureId())
      families[*method.getSignatureId()].push_back(method);
  }
  design.walk([&](Operation *op) {
    if (isa<sim::SimCallOp, sim::SimClassDirectCallOp,
            sim::SimClassVirtualCallOp>(op))
      calls.push_back(op);
  });
  auto merge = [](Targets &destination, const Targets &source) {
    size_t before = destination.size();
    destination.insert(source.begin(), source.end());
    return before != destination.size();
  };
  auto familyTargets = [&](uint64_t signature) {
    Targets result;
    for (auto method : families[signature])
      if (auto implementation = method.getImplementation())
        if (auto function = functions.lookup(*implementation))
          merge(result, targets[function]);
    return result;
  };
  auto callTargets = [&](Operation *call) {
    if (auto virtualCall = dyn_cast<sim::SimClassVirtualCallOp>(call))
      return familyTargets(virtualCall.getSignatureId());
    auto callee = call->getAttrOfType<FlatSymbolRefAttr>("callee");
    auto function =
        callee ? functions.lookup(callee.getValue()) : sim::SimFuncOp{};
    return function ? targets[function] : Targets{};
  };
  bool changed;
  do {
    changed = false;
    // Every implementation of one virtual ABI family must agree, including
    // overrides that never themselves take an exceptional return.
    for (auto &family : families) {
      Targets all = familyTargets(family.first);
      for (auto method : family.second)
        if (auto implementation = method.getImplementation())
          if (auto function = functions.lookup(*implementation))
            changed |= merge(targets[function], all);
    }
    for (Operation *call : calls) {
      auto owner = call->getParentOfType<sim::SimFuncOp>();
      if (owner && owner.getEntryKind() == sim::EntryKind::Function)
        changed |= merge(targets[owner], callTargets(call));
    }
  } while (changed);

  struct Boundary {
    Value activation;
    Block *body = nullptr;
    Block *exit = nullptr;
    SmallVector<Value> operands;
  };
  struct CallEscape {
    Operation *call;
    Targets targets;
    DenseMap<uint64_t, Boundary> boundaries;
  };
  SmallVector<CallEscape> affectedCalls;
  DominanceInfo dominance(design);
  for (Operation *call : calls) {
    Targets exits = callTargets(call);
    if (exits.empty())
      continue;
    CallEscape entry{call, std::move(exits), DenseMap<uint64_t, Boundary>()};
    auto owner = call->getParentOfType<sim::SimFuncOp>();
    owner.walk([&](Operation *operation) {
      Boundary boundary;
      if (auto resumable = dyn_cast<sim::SimControlBoundaryOp>(operation)) {
        boundary = {resumable.getActivation(), resumable.getBody(),
                    resumable.getResume(),
                    SmallVector<Value>(resumable.getResumeOperands())};
      } else if (auto local =
                     dyn_cast<sim::SimControlLocalBoundaryOp>(operation)) {
        boundary = {
            local.getActivation(), local.getBody(), local.getExit(), {}};
      } else {
        return;
      }
      auto enter = boundary.activation.getDefiningOp<sim::SimControlEnterOp>();
      if (enter && entry.targets.count(enter.getTargetId()) &&
          dominance.dominates(boundary.body, call->getBlock()))
        entry.boundaries.try_emplace(enter.getTargetId(), std::move(boundary));
    });
    affectedCalls.push_back(std::move(entry));
  }
  Builder types(design.getContext());
  Type statusType = types.getI64Type();
  auto extended = [&](FunctionType original) {
    SmallVector<Type> results(original.getResults());
    results.push_back(statusType);
    return FunctionType::get(design.getContext(), original.getInputs(),
                             results);
  };
  for (auto &entry : functions) {
    auto function = entry.getValue();
    if (targets[function].empty())
      continue;
    if (function.isExternal())
      return function.emitOpError(
          "external ABI cannot propagate a source control escape");
    function.setFunctionType(extended(function.getFunctionType()));
    function.walk([&](sim::SimReturnOp result) {
      Value selected;
      SmallVector<sim::SimControlNonlocalExitOp> markers;
      for (auto marker :
           result->getBlock()->getOps<sim::SimControlNonlocalExitOp>()) {
        selected = marker.getSelected();
        markers.push_back(marker);
      }
      OpBuilder builder(result);
      Value status =
          selected
              ? selected
              : arith::ConstantIntOp::create(builder, result.getLoc(), 0, 64)
                    .getResult();
      result->insertOperands(result.getNumOperands(), ValueRange{status});
      for (auto marker : markers)
        marker.erase();
    });
  }
  for (auto &entry : methods) {
    auto method = entry.getValue();
    bool affected = method.getSignatureId() &&
                    !familyTargets(*method.getSignatureId()).empty();
    if (auto implementation = method.getImplementation())
      if (auto function = functions.lookup(*implementation))
        affected |= !targets[function].empty();
    if (affected && !method.getIsTask())
      method.setFunctionTypeAttr(TypeAttr::get(
          extended(cast<FunctionType>(method.getFunctionType()))));
  }
  for (CallEscape &entry : affectedCalls) {
    Operation *old = entry.call;
    Location loc = old->getLoc();
    auto owner = old->getParentOfType<sim::SimFuncOp>();
    SmallVector<Value> observations;
    ArrayAttr endingTargets;
    if (auto marker = dyn_cast_or_null<sim::SimVPICallObservationOp>(
            old->getNextNode())) {
      llvm::append_range(observations, marker.getObserved());
      endingTargets = marker.getEndingTargets();
      marker.erase();
    }
    OpBuilder builder(old);
    OperationState state(loc, old->getName());
    state.addOperands(old->getOperands());
    state.addAttributes(old->getAttrs());
    state.addTypes(old->getResultTypes());
    state.addTypes(statusType);
    Operation *call = builder.create(state);
    for (auto [oldValue, newValue] :
         llvm::zip(old->getResults(), call->getResults()))
      oldValue.replaceAllUsesWith(newValue);
    old->erase();
    Value status = call->getResults().back();
    Block *head = call->getBlock();
    Block *normal = head->splitBlock(std::next(call->getIterator()));
    auto *abnormal = new Block;
    owner.getBody().getBlocks().insert(normal->getIterator(), abnormal);
    builder.setInsertionPointToEnd(head);
    Value zero = arith::ConstantIntOp::create(builder, loc, 0, 64);
    Value success = arith::CmpIOp::create(
        builder, loc, arith::CmpIPredicate::eq, status, zero);
    cf::CondBranchOp::create(builder, loc, success, normal, abnormal);
    builder.setInsertionPointToStart(abnormal);
    for (uint64_t target : entry.targets) {
      auto boundary = entry.boundaries.lookup(target);
      if (!boundary.activation)
        continue;
      auto *next = new Block;
      owner.getBody().getBlocks().insert(normal->getIterator(), next);
      Value matches = sim::SimControlMatchOp::create(builder, loc, status,
                                                     boundary.activation);
      auto *exit = new Block;
      owner.getBody().getBlocks().insert(normal->getIterator(), exit);
      cf::CondBranchOp::create(builder, loc, matches, exit, next);
      builder.setInsertionPointToStart(exit);
      SmallVector<Value> ended;
      for (auto [index, reference] : llvm::enumerate(observations))
        if (llvm::is_contained(
                cast<DenseI64ArrayAttr>(endingTargets[index]).asArrayRef(),
                static_cast<int64_t>(target)))
          ended.push_back(reference);
      if (!ended.empty())
        sim::SimVPIFrameObservationEndOp::create(builder, loc, ended);
      cf::BranchOp::create(builder, loc, boundary.exit, boundary.operands);
      builder.setInsertionPointToStart(next);
    }
    if (!observations.empty())
      sim::SimVPIFrameObservationEndOp::create(builder, loc, observations);
    SmallVector<Value> results;
    auto resultTypes = owner.getFunctionType().getResults();
    bool propagates = owner.getEntryKind() == sim::EntryKind::Function;
    for (Type type : propagates ? resultTypes.drop_back() : resultTypes) {
      Value value = createDefaultValue(builder, loc, type);
      if (!value)
        return owner.emitOpError("cannot form an exceptional callable return");
      results.push_back(value);
    }
    if (propagates)
      results.push_back(status);
    sim::SimReturnOp::create(builder, loc, results);
  }
  SmallVector<sim::SimControlLocalBoundaryOp> localBoundaries;
  design.walk([&](sim::SimControlLocalBoundaryOp boundary) {
    localBoundaries.push_back(boundary);
  });
  for (auto boundary : localBoundaries) {
    OpBuilder builder(boundary);
    cf::BranchOp::create(builder, boundary.getLoc(), boundary.getBody());
    boundary.erase();
  }
  SmallVector<sim::SimVPICallObservationOp> observations;
  design.walk(
      [&](sim::SimVPICallObservationOp op) { observations.push_back(op); });
  for (auto op : observations)
    op.erase();
  return success();
}

// Source calls are frozen before per-unit lowering, while continuation edges
// become concrete only afterwards. Attach the protocol here so every selected
// virtual target has its own exact ticket and post-return continuation.
class TalosSimInstrumentVPIFramesPass
    : public impl::TalosSimInstrumentVPIFramesPassBase<
          TalosSimInstrumentVPIFramesPass> {
public:
  void runOnOperation() override {
    auto design = getOperation();
    if (failed(propagateVPIControlEscapes(design)))
      return signalPassFailure();
    SymbolTable symbols(design);
    llvm::DenseSet<uint64_t> initializerUnits;
    for (auto binding : design.getOps<sim::SimVPIInitializerBindingOp>())
      initializerUnits.insert(binding.getCodeUnitId());
    SmallVector<Operation *> calls;
    design.walk([&](Operation *operation) {
      if (!isa<sim::SimCallOp, sim::SimTaskCallOp, sim::SimClassVirtualCallOp,
               sim::SimClassVirtualTaskCallOp, sim::SimDPICallOp>(operation))
        return;
      auto function = operation->getParentOfType<sim::SimFuncOp>();
      auto codeUnitID =
          function ? function->getAttrOfType<IntegerAttr>("code_unit_id")
                   : IntegerAttr{};
      if (function &&
          (sim::has<sim::metadata::VpiFrameInstrumentation>(function) ||
           (codeUnitID && initializerUnits.contains(codeUnitID.getInt()))) &&
          sim::has<sim::metadata::VpiCallSite>(operation))
        calls.push_back(operation);
    });
    for (Operation *operation : calls) {
      auto function = operation->getParentOfType<sim::SimFuncOp>();
      auto site = sim::get<sim::metadata::VpiCallSite>(operation);
      auto declaration = symbols.lookup<sim::SimVPICallDeclOp>(site.getValue());
      if (!declaration || function.getNumArguments() == 0 ||
          !isa<sim::ContextType>(function.getArgument(0).getType())) {
        operation->emitOpError("frame instrumentation requires an exact source "
                               "call and runtime context");
        return signalPassFailure();
      }
      // This pass is only run once after source lowering. Authored primitive
      // IR is not selected without the explicit source instrumentation marker.
      OpBuilder builder(operation);
      Value context = function.getArgument(0);
      Value ticket = sim::SimVPICallPrepareOp::create(
          builder, operation->getLoc(), context, site);
      if (auto foreign = dyn_cast<sim::SimDPICallOp>(operation)) {
        auto callee = declaration.getCalleeCodeUnitId();
        if (!callee) {
          operation->emitOpError(
              "direct DPI import has no exact callable binding");
          return signalPassFailure();
        }
        Value activation = sim::SimVPIFrameEnterForeignOp::create(
            builder, operation->getLoc(), context, site,
            builder.getI64IntegerAttr(*callee));
        builder.setInsertionPointAfter(operation);
        sim::SimVPIFrameLeaveOp::create(builder, operation->getLoc(), context,
                                        activation, ValueRange{});
        sim::SimVPICallFinishOp::create(builder, operation->getLoc(), context,
                                        ticket);
        continue;
      }
      if (isa<sim::SimTaskCallOp, sim::SimClassVirtualTaskCallOp>(operation)) {
        Block *continuation = operation->getSuccessor(0);
        auto *resume = new Block;
        for (auto argument : continuation->getArguments())
          resume->addArgument(argument.getType(), argument.getLoc());
        function.getBody().getBlocks().insert(continuation->getIterator(),
                                              resume);
        operation->setSuccessor(resume, 0);
        builder.setInsertionPointToStart(resume);
        sim::SimVPICallFinishOp::create(builder, operation->getLoc(), context,
                                        ticket);
        cf::BranchOp::create(builder, operation->getLoc(), continuation,
                             resume->getArguments());
      } else {
        builder.setInsertionPointAfter(operation);
        sim::SimVPICallFinishOp::create(builder, operation->getLoc(), context,
                                        ticket);
      }
    }
    // A generated net resolver helper has no source activation of its own.
    // Its exact resolver call can still prepare a Net-origin activation when
    // the selected source function has an instrumented callee prologue.
    SmallVector<sim::SimCallOp> resolutionCalls;
    design.walk([&](sim::SimCallOp call) {
      if (sim::has<sim::metadata::VpiResolutionNet>(call))
        resolutionCalls.push_back(call);
    });
    for (auto call : resolutionCalls) {
      auto callee = symbols.lookup<sim::SimFuncOp>(call.getCallee());
      if (!callee || !sim::has<sim::metadata::VpiFrameInstrumentation>(callee))
        continue;
      auto owner = call->getParentOfType<sim::SimFuncOp>();
      if (!owner || owner.getNumArguments() == 0 ||
          !isa<sim::ContextType>(owner.getArgument(0).getType()) ||
          sim::has<sim::metadata::VpiCallSite>(call)) {
        call.emitOpError("resolution frame instrumentation requires a "
                         "generated exact call and runtime context");
        return signalPassFailure();
      }
      OpBuilder builder(call);
      Value context = owner.getArgument(0);
      Value ticket = sim::SimVPIResolutionPrepareOp::create(
          builder, call.getLoc(), context,
          sim::get<sim::metadata::VpiResolutionNet>(call));
      builder.setInsertionPointAfter(call);
      sim::SimVPICallFinishOp::create(builder, call.getLoc(), context, ticket);
      sim::remove<sim::metadata::VpiResolutionNet>(call);
    }
  }
};

// Initialization bindings have no observable effect in a closed design that
// neither uses its random streams nor observes logical process identity.
// Inspect lowered effects after pruning: direct calls/spawns are represented
// by the complete sibling function inventory, while foreign calls and external
// function declarations keep the bindings conservatively.
struct TalosSimPruneUnusedInitializationBindingsPass
    : impl::TalosSimPruneUnusedInitializationBindingsPassBase<
          TalosSimPruneUnusedInitializationBindingsPass> {
  using Base::Base;

  void runOnOperation() override {
    bool observable = false;
    bool usesSourceStreams = false;
    DenseSet<FlatSymbolRefAttr> objectRandomFields;
    for (auto declaration :
         getOperation().getBody().front().getOps<sim::SimClassDeclOp>()) {
      if (auto field = sim::get<sim::metadata::RandomStateField>(declaration))
        objectRandomFields.insert(field);
      if (auto field =
              sim::get<sim::metadata::RandomIncrementField>(declaration))
        objectRandomFields.insert(field);
    }
    auto isObjectRandomField = [&](Value reference) {
      auto field = reference.getDefiningOp<sim::SimClassFieldRefOp>();
      return field && objectRandomFields.contains(field.getFieldAttr());
    };
    auto onlySeedsObject = [&](Value value) {
      auto isSeedStore = [&](Operation *user) {
        auto store = dyn_cast<sim::SimManagedStoreOp>(user);
        return store && isObjectRandomField(store.getReference());
      };
      // Class allocation initializes its hidden state even when the design
      // never reads it. The increment is initialized with its low bit set.
      return llvm::all_of(value.getUsers(), [&](Operation *user) {
        if (auto increment = dyn_cast<arith::OrIOp>(user))
          return llvm::all_of(increment.getResult().getUsers(), isSeedStore);
        return isSeedStore(user);
      });
    };
    SmallVector<sim::SimRandomInitializationEnterOp> entries;
    SmallVector<sim::SimRandomInitializationLeaveOp> exits;
    SmallVector<sim::SimMonitorControlOp> monitorControls;
    bool hasMonitor = false;
    getOperation().walk([&](Operation *operation) {
      if (auto registration = dyn_cast<sim::SimMonitorRegisterOp>(operation))
        hasMonitor |= !registration.getDescriptor();
      if (auto control = dyn_cast<sim::SimMonitorControlOp>(operation)) {
        monitorControls.push_back(control);
        return;
      }
      if (auto enter =
              dyn_cast<sim::SimRandomInitializationEnterOp>(operation)) {
        entries.push_back(enter);
        return;
      }
      if (auto leave =
              dyn_cast<sim::SimRandomInitializationLeaveOp>(operation)) {
        exits.push_back(leave);
        return;
      }
      if (isa<sim::SimCallOp, sim::SimTaskCallOp, sim::SimSpawnOp,
              sim::SimLegacyRandomOp>(operation))
        return;
      if (auto draw = dyn_cast<sim::SimRandomNextOp>(operation))
        usesSourceStreams |= !onlySeedsObject(draw.getResult());
      if (auto load = dyn_cast<sim::SimManagedLoadOp>(operation))
        usesSourceStreams |= isObjectRandomField(load.getReference());
      usesSourceStreams |=
          isa<sim::SimRandomBoundedOp,
              sim::SimRandomSeedOp, sim::SimRandomStateOp,
              sim::SimRandomSetStateOp, sim::SimRandomSolveOp,
              sim::SimRandomSolveWideOp, sim::SimRandomCycleSampleOp,
              sim::SimProcessRandomStateOp, sim::SimProcessSetRandomStateOp>(
              operation);
      if (auto function = dyn_cast<sim::SimFuncOp>(operation))
        observable |= function.isExternal();
      observable |=
          analysis::mayRunForeignDesignCode(operation) ||
          isa<sim::SimProcessCurrentOp, sim::SimProcessRandomStateOp,
              sim::SimProcessSetRandomStateOp, sim::SimProcessControlOp>(
              operation);
      if (auto interface = dyn_cast<MemoryEffectOpInterface>(operation)) {
        SmallVector<MemoryEffects::EffectInstance> effects;
        interface.getEffects(effects);
        for (const auto &effect : effects)
          observable |= effect.getResource() == sim::RNGResource::get();
      }
    });
    // Only a registered $monitor observes the flag. File monitors are
    // independent (21.2.3, 21.3.2). With a possible registration, enabling
    // can call arbitrary code, including a user of a random stream.
    for (auto control : monitorControls) {
      if (hasMonitor)
        observable |= control.getEnabled();
      else
        control.erase();
    }
    // A stream is reserved from the initialization RNG of its scope, which goes
    // below where nothing draws from one, such as with only a randomize() of a
    // handle that never holds an object.
    if (usesSourceStreams && observable) {
      // Unit bodies have been lowered and dead symbols removed. Reserve
      // seeds at the original creation points before scheduling and fusion
      // change which root actors are spawned (IEEE 1800-2023 18.14.1).
      SymbolTable symbols(getOperation());
      for (auto enter : entries) {
        auto root = enter->getParentOfType<sim::SimFuncOp>();
        if (!root || root.getEntryKind() != sim::EntryKind::RootInitializer)
          continue;
        Operation *next = enter->getNextNode();
        while (next && isMemoryEffectFree(next))
          next = next->getNextNode();
        auto spawn = dyn_cast_or_null<sim::SimSpawnOp>(next);
        if (!spawn)
          continue;
        auto actor = symbols.lookup<sim::SimFuncOp>(spawn.getCallee());
        if (!actor || !actor.getCodeUnitIdAttr())
          continue;
        OpBuilder builder(spawn);
        sim::SimRandomReserveSourceOp::create(
            builder, spawn.getLoc(), enter.getExecutionContext(),
            actor.getCodeUnitIdAttr());
      }
    }
    if (observable)
      return;
    for (auto leave : exits)
      leave.erase();
    for (auto enter : entries)
      enter.erase();
  }
};

struct TalosToSimulationPipelineOptions
    : PassPipelineOptions<TalosToSimulationPipelineOptions> {
  Option<bool> upf{*this, "upf", llvm::cl::desc("elaborate UPF power intent"),
                   llvm::cl::init(false)};
  Option<unsigned> workers{*this, "workers",
                           llvm::cl::desc("number of generated worker lanes"),
                           llvm::cl::init(1)};
  Option<std::string> vpi{
      *this, "vpi", llvm::cl::desc("VPI visibility mode: off, read, or full"),
      llvm::cl::init("off")};
  Option<bool> instrumentVPIFrames{
      *this, "instrument-vpi-frames",
      llvm::cl::desc(
          "enable source frame probes while bridge coverage is developed"),
      llvm::cl::init(false)};
  Option<unsigned> optLevel{*this, "opt-level",
                            llvm::cl::desc("optimization level from 0 to 3"),
                            llvm::cl::init(3)};
  Option<bool> earlySymbolDCE{
      *this, "early-symbol-dce",
      llvm::cl::desc("prune unreachable prepared symbols before unit lowering"),
      llvm::cl::init(true)};
  Option<std::string> staticSpecialization{
      *this, "static-specialization",
      llvm::cl::desc("static state/NBA specialization: auto, off, or on"),
      llvm::cl::init("auto")};
  Option<std::string> clockedKernels{
      *this, "clocked-kernels",
      llvm::cl::desc("clocked kernels: off, immediate, or deferred"),
      llvm::cl::init("deferred")};
  Option<bool> observedKernels{
      *this, "observed-kernels",
      llvm::cl::desc(
          "resume each clock edge's Observed waiters as one process"),
      llvm::cl::init(true)};
  Option<std::string> forwardCopies{
      *this, "forward-copies",
      llvm::cl::desc("substitute single-driver continuous assignments into "
                     "their readers: on, off, or census"),
      llvm::cl::init("on")};
  Option<bool> evalHandoffs{
      *this, "eval-handoffs",
      llvm::cl::desc("give processes with Active handoffs eval bodies"),
      llvm::cl::init(true)};
};

/// The executable boundary is defined by the operations that may remain, not
/// merely by their dialect. In particular, BuiltinDialect also owns temporary
/// conversion operations that are not executable simulation IR.
static bool isExecutableOperation(Operation *op, ModuleOp root) {
  return op == root.getOperation() ||
         isa_and_nonnull<sim::TalosSimulationDialect, arith::ArithDialect,
                         cf::ControlFlowDialect, math::MathDialect>(
             op->getDialect());
}

static bool isExecutableType(Type type) {
  if (auto integer = dyn_cast<IntegerType>(type))
    return integer.isSignless();
  if (isa<FloatType>(type))
    return true;
  return isa<FunctionType>(type) || isa<runtime::StatusType>(type) ||
         isa<sim::ContextType, sim::BytesType, sim::LogicType, sim::TimeType,
             sim::RefType, sim::NetType, sim::DriverType, sim::EventType,
             sim::ProcessType, sim::ClassHandleType, sim::CovergroupHandleType,
             sim::VirtualInterfaceType, sim::ChandleType, sim::StringType,
             sim::DynamicArrayType, sim::QueueType, sim::MailboxType,
             sim::BoxType, sim::SemaphoreType, sim::AssocArrayType,
             sim::ReferencePathType, sim::ManagedRefType, sim::ArgumentRefType,
             sim::ControlType, sim::ObserverType, sim::ManagedWatchType>(
             type) ||
         sim::isAggregateType(type);
}

static bool containsForbiddenType(Type type) {
  bool forbidden = false;
  type.walk([&](Type nested) { forbidden |= !isExecutableType(nested); });
  return forbidden;
}

// Definition member declarations by the symbol table that holds them. A flat
// reference names one of them exactly when lookupNearestSymbolFrom would find
// it, without scanning the table once per reference.
using DefinitionMemberTables = DenseMap<Operation *, llvm::StringSet<>>;

// Attribute and type storage is immutable. Verify each distinct value once
// per subtree, retaining the original per-operation diagnostics for failures.
// Function workers share only the frozen inventories of symbols.
static LogicalResult
verifyExecutableSubtree(Operation *root, ModuleOp module,
                        const llvm::StringSet<> &executableSymbols,
                        const DefinitionMemberTables &definitionMembers,
                        bool skipFunctions) {
  auto isDefinitionMember = [&](Operation *from, SymbolRefAttr reference) {
    if (!reference.getNestedReferences().empty())
      return isa_and_nonnull<sim::SimVPIDefinitionMemberDeclOp>(
          SymbolTable::lookupNearestSymbolFrom(from, reference));
    auto found =
        definitionMembers.find(SymbolTable::getNearestSymbolTable(from));
    return found != definitionMembers.end() &&
           found->second.contains(reference.getRootReference().getValue());
  };
  bool invalid = false;
  DenseMap<Type, bool> types;
  auto forbiddenType = [&](Type type) {
    auto [entry, inserted] = types.try_emplace(type, false);
    if (inserted)
      entry->second = containsForbiddenType(type);
    return entry->second;
  };
  struct AttributeInventory {
    SmallVector<Type, 1> forbiddenTypes;
    SmallVector<SymbolRefAttr, 1> references;
  };
  DenseMap<Attribute, AttributeInventory> attributes;
  root->walk<WalkOrder::PreOrder>([&](Operation *op) {
    if (skipFunctions && isa<sim::SimFuncOp>(op))
      return WalkResult::skip();
    if (isa<sim::SimCovergroupClockingSpawnOp,
            sim::SimCovergroupBlockEventPlanOp>(op)) {
      op->emitError("deferred covergroup sampler survived its design-level "
                    "materialization pass");
      invalid = true;
    }
    if (!isExecutableOperation(op, module)) {
      op->emitError() << "operation from dialect '"
                      << op->getName().getDialectNamespace()
                      << "' survived simulation finalization";
      invalid = true;
    }
    for (Type type : op->getOperandTypes())
      if (forbiddenType(type)) {
        op->emitError() << "operand contains a forbidden semantic type "
                        << type;
        invalid = true;
      }
    for (Type type : op->getResultTypes())
      if (forbiddenType(type)) {
        op->emitError() << "result contains a forbidden semantic type " << type;
        invalid = true;
      }
    for (Region &region : op->getRegions())
      for (Block &block : region)
        for (BlockArgument argument : block.getArguments())
          if (forbiddenType(argument.getType())) {
            op->emitError()
                << "region block argument contains a forbidden semantic type "
                << argument.getType();
            invalid = true;
          }
    for (NamedAttribute named : op->getAttrs()) {
      auto [entry, inserted] = attributes.try_emplace(named.getValue());
      if (inserted) {
        named.getValue().walk([&, &entry = entry](Type type) {
          if (forbiddenType(type))
            entry->second.forbiddenTypes.push_back(type);
        });
        named.getValue().walk([&, &entry = entry](SymbolRefAttr reference) {
          entry->second.references.push_back(reference);
        });
      }
      for (Type type : entry->second.forbiddenTypes) {
        op->emitError() << "attribute contains a forbidden semantic type "
                        << type;
        invalid = true;
      }
      for (SymbolRefAttr reference : entry->second.references) {
        bool callTarget =
            isa<sim::SimCallOp, sim::SimTaskCallOp, sim::SimSpawnOp>(op) &&
            named.getName() == sim::SimCallOp::getCalleeAttrName(op->getName());
        bool observerTarget =
            isa<sim::SimObserverBindOp>(op) &&
            named.getName() ==
                sim::SimObserverBindOp::getEvaluatorAttrName(op->getName());
        bool graphReference =
            isa<sim::SimDesignOp>(op) &&
            named.getName() ==
                sim::SimDesignOp::getComputeGraphAttrName(op->getName());
        bool executableReference =
            reference.getNestedReferences().empty() &&
            executableSymbols.contains(reference.getRootReference());
        bool definitionReference =
            ((isa<sim::SimScopeDeclOp>(op) &&
              named.getName() == sim::SimScopeDeclOp::getVpiDefinitionAttrName(
                                     op->getName())) ||
             (isa<sim::SimVPIDefinitionBindingOp>(op) &&
              named.getName() ==
                  sim::SimVPIDefinitionBindingOp::getDefinitionAttrName(
                      op->getName())) ||
             (isa<sim::SimVPIExpressionDeclOp>(op) &&
              named.getName() ==
                  sim::SimVPIExpressionDeclOp::getDefinitionAttrName(
                      op->getName())) ||
             (isa<sim::SimVPIDefinitionMemberDeclOp>(op) &&
              named.getName() ==
                  sim::SimVPIDefinitionMemberDeclOp::getDefinitionAttrName(
                      op->getName())) ||
             (isa<sim::SimVPIDefinitionSpecializationDeclOp>(op) &&
              named.getName() == sim::SimVPIDefinitionSpecializationDeclOp::
                                     getDefinitionAttrName(op->getName()))) &&
            reference.getNestedReferences().empty();
        bool specializationReference =
            ((isa<sim::SimScopeDeclOp>(op) &&
              named.getName() ==
                  sim::SimScopeDeclOp::getVpiSpecializationAttrName(
                      op->getName())) ||
             (isa<sim::SimVPIDefinitionMemberSpecializationOp>(op) &&
              named.getName() ==
                  sim::SimVPIDefinitionMemberSpecializationOp::
                      getSpecializationAttrName(op->getName()))) &&
            reference.getNestedReferences().empty();
        bool definitionMemberReference =
            isa<sim::SimVPIDefinitionTypeDefaultOp,
                sim::SimVPIDefinitionMemberSpecializationOp,
                sim::SimVPIDefinitionMemberInstanceBindingOp,
                sim::SimVPIDefinitionMemberInstanceRelationOp>(op) &&
            named.getName() ==
                (isa<sim::SimVPIDefinitionTypeDefaultOp>(op)
                     ? sim::SimVPIDefinitionTypeDefaultOp::getMemberAttrName(
                           op->getName())
                 : isa<sim::SimVPIDefinitionMemberSpecializationOp>(op)
                     ? sim::SimVPIDefinitionMemberSpecializationOp::
                           getMemberAttrName(op->getName())
                 : isa<sim::SimVPIDefinitionMemberInstanceBindingOp>(op)
                     ? sim::SimVPIDefinitionMemberInstanceBindingOp::
                           getMemberAttrName(op->getName())
                     : sim::SimVPIDefinitionMemberInstanceRelationOp::
                           getMemberAttrName(op->getName())) &&
            reference.getNestedReferences().empty();
        // Contextual definition members are VPI metadata references, not
        // executable callees. Their SymbolUser verifier checks that the
        // scope's definition matches the referenced member before finalization.
        bool contextualMemberReference = false;
        if (auto relation = dyn_cast<sim::SimVPIRelationDeclOp>(op))
          if (named.getName() == relation.getSourceAttrName() ||
              named.getName() == relation.getTargetAttrName())
            if (auto endpoint =
                    dyn_cast<sim::VPIObjectRefAttr>(named.getValue()))
              contextualMemberReference =
                  endpoint.getKind() ==
                      sim::VPIObjectRefKind::DefinitionMember &&
                  endpoint.getSymbol() == reference;
        if (auto binding =
                dyn_cast<sim::SimVPIDefinitionMemberInstanceBindingOp>(op))
          if (named.getName() == binding.getExprTargetAttrName()) {
            auto endpoint = binding.getExprTarget();
            contextualMemberReference =
                endpoint.getKind() == sim::VPIObjectRefKind::DefinitionMember &&
                endpoint.getSymbol() == reference;
          }
        if (auto projection = dyn_cast<sim::SimVPIExpressionDeclOp>(op))
          if (named.getName() == projection.getMatchedSubjectAttrName())
            if (auto subject = projection.getMatchedSubjectAttr())
              contextualMemberReference =
                  subject.getKind() ==
                      sim::VPIObjectRefKind::DefinitionMember &&
                  subject.getSymbol() == reference;
        bool originalDefaultReference = false;
        if (auto endpoint = dyn_cast<sim::VPIObjectRefAttr>(named.getValue());
            endpoint && endpoint.getKind() == sim::VPIObjectRefKind::Symbol &&
            endpoint.getSymbol() == reference) {
          if (auto relation = dyn_cast<sim::SimVPIRelationDeclOp>(op))
            originalDefaultReference =
                named.getName() == relation.getSourceAttrName() ||
                named.getName() == relation.getTargetAttrName();
          else if (auto expression = dyn_cast<sim::SimVPIExpressionDeclOp>(op))
            originalDefaultReference =
                expression.getDefinitionAttr() &&
                named.getName() == expression.getOwnerAttrName();
          originalDefaultReference &= isDefinitionMember(op, reference);
        }
        bool allowed = callTarget || observerTarget || graphReference ||
                       executableReference || definitionReference ||
                       specializationReference || definitionMemberReference ||
                       contextualMemberReference || originalDefaultReference;
        if (!allowed) {
          op->emitError() << "disallowed symbol reference " << reference;
          invalid = true;
        }
      }
    }
    if (isa<sim::TalosSimulationDialect>(op->getDialect()) &&
        !isa<MemoryEffectOpInterface>(op) &&
        !op->hasTrait<OpTrait::HasRecursiveMemoryEffects>()) {
      op->emitError("core operation has no precise memory-effect interface");
      invalid = true;
    }
    return WalkResult::advance();
  });
  return failure(invalid);
}

class TalosSimFinalizePass
    : public impl::TalosSimFinalizePassBase<TalosSimFinalizePass> {
public:
  void runOnOperation() override;
};

void TalosSimFinalizePass::runOnOperation() {
  ModuleOp module = getOperation();
  bool invalid = false;

  // Coverage keepalives are explicit SymbolUser edges needed only until the
  // final symbol-pruning pass. They are compiler inventory markers rather than
  // executable runtime operations.
  SmallVector<sim::SimCoverageKeepaliveOp> coverageKeepalives;
  module.walk([&](sim::SimCoverageKeepaliveOp op) {
    coverageKeepalives.push_back(op);
  });
  for (sim::SimCoverageKeepaliveOp op : coverageKeepalives)
    op.erase();

  // This is deliberately a module pass: operation passes must never mutate
  // ancestors or siblings, and design passes may execute concurrently.
  SmallVector<Operation *> obsoleteSemanticRoots;
  module.walk<WalkOrder::PreOrder>([&](Operation *op) {
    if (isa<sim::SimDesignOp>(op))
      return WalkResult::skip();
    if (!isSemanticOp(op))
      return WalkResult::advance();
    obsoleteSemanticRoots.push_back(op);
    return WalkResult::skip();
  });
  for (Operation *op : obsoleteSemanticRoots)
    op->erase();

  llvm::StringSet<> executableSymbols;
  DefinitionMemberTables definitionMembers;
  module.walk([&](Operation *op) {
    if (auto member = dyn_cast<sim::SimVPIDefinitionMemberDeclOp>(op)) {
      Operation *table = op->getParentOp();
      if (table && table->hasTrait<OpTrait::SymbolTable>() &&
          op->getBlock() == &table->getRegion(0).front())
        definitionMembers[table].insert(member.getSymName());
    }
    if (!isa<sim::SimCovergroupDeclOp, sim::SimVPIObjectAnchorOp,
             sim::SimVPINettypeDeclOp, sim::SimVPITypespecDeclOp,
             sim::SimVPIUnresolvedTypeAliasDeclOp,
             sim::SimVPILexicalClassTypespecDeclOp,
             sim::SimVPIClassExtendsDeclOp,
             sim::SimVPIClassParameterAssignDeclOp, sim::SimVPIBoxTypeDeclOp,
             sim::SimVPIClassMemberDeclOp, sim::SimVPIEventBindingOp,
             sim::SimVPIThreadOriginBindingOp, sim::SimVPICallDeclOp,
             sim::SimVPICodeUnitScopeBindingOp, sim::SimVPIInitializerBindingOp,
             sim::SimVPITerminalDriverBindingOp, sim::SimVPIExpressionDeclOp,
             sim::SimVPIDefinitionTypeDefaultOp, sim::SimVPIClassCallDispatchOp,
             sim::SimVPILocalDeclOp, sim::SimVPIForeachDeclOp,
             sim::SimVPIStaticLocalBindingOp, sim::SimVPICallableDeclOp,
             sim::SimVPIInterfaceMemberDeclOp,
             sim::SimVPIInterfaceInstanceBindingOp,
             sim::SimVPIInterfaceCallDispatchOp, sim::SimClassDeclOp,
             sim::SimClassFieldDeclOp, sim::SimClassMethodDeclOp,
             sim::SimRandomConstraintTemplateOp, sim::SimFuncOp>(op))
      return;
    if (auto name =
            op->getAttrOfType<StringAttr>(SymbolTable::getSymbolAttrName()))
      executableSymbols.insert(name.getValue());
  });

  // Module cleanup and symbol discovery are complete. Verify module metadata
  // once, then verify and clean each isolated function independently.
  invalid |= failed(verifyExecutableSubtree(module, module, executableSymbols,
                                            definitionMembers,
                                            /*skipFunctions=*/true));
  SmallVector<sim::SimFuncOp> functions;
  sim::forEachDesignOp(
      module, [&](sim::SimFuncOp function) { functions.push_back(function); });

  invalid |= failed(failableParallelForEach(
      module.getContext(), functions, [&](sim::SimFuncOp function) {
        LogicalResult verified =
            verifyExecutableSubtree(function, module, executableSymbols,
                                    definitionMembers, /*skipFunctions=*/false);
        sim::remove<sim::metadata::Bindings>(function);
        sim::remove<sim::metadata::DelayScale>(function);
        sim::remove<sim::metadata::DelayQuantum>(function);
        sim::remove<sim::metadata::RuntimePropagationUnitDelay>(function);
        sim::remove<sim::metadata::RuntimeChargeDecay>(function);
        sim::remove<sim::metadata::Lowered>(function);
        sim::remove<sim::metadata::ThisArgument>(function);
        sim::remove<sim::metadata::Constructor>(function);
        return verified;
      }));

  if (invalid)
    signalPassFailure();
}

} // namespace

static void buildTalosToSimulationPipelineImpl(
    OpPassManager &manager, uint32_t workers, StringRef vpiMode,
    uint32_t optLevel, StringRef staticSpecialization, bool earlySymbolDCE,
    StringRef clockedKernels, bool instrumentVPIFrames, StringRef forwardCopies,
    bool enableUPF, bool pruneVPIInventory, bool closedModel,
    bool observedKernels, bool evalHandoffs, bool bytecode, bool evalSchedule) {
  // talos-sim-prepare: the inventory pass, then the design pass.
  TalosSimPrepareInventoryPassOptions inventoryOptions;
  inventoryOptions.pruneUnusedCoverage = earlySymbolDCE && vpiMode == "off";
  inventoryOptions.preserveVPIMethodBindings = vpiMode != "off";
  manager.addPass(createTalosSimPrepareInventoryPass(inventoryOptions));
  TalosSimPrepareDesignPassOptions prepareOptions;
  // Rebuilding a local value for each part write can cost more than a store
  // through a reference, especially in a loop or for a padded structure.
  prepareOptions.optimizePartialOutputs = optLevel > 0 && !bytecode;
  prepareOptions.optimizeInputNets =
      closedModel && vpiMode == "off" && !enableUPF;
  // Source inventory may outlive executable code. Only a VPI profile needs
  // method bindings to retain otherwise unreachable implementations for
  // queries.
  prepareOptions.preserveVPIMethodBindings = vpiMode != "off";
  prepareOptions.preserveVPIBoxBindings = vpiMode != "off";
  prepareOptions.enableVPITimingWrites = vpiMode == "full";
  prepareOptions.preserveVPIFrames = instrumentVPIFrames && vpiMode == "full";
  manager.addPass(createTalosSimPrepareDesignPass(std::move(prepareOptions)));
  // Preparation freezes dynamic class dispatch, factory initialization, and
  // external entry points into explicit symbol references. Prune unreachable
  // private code units before paying the per-function lowering cost.
  if (earlySymbolDCE) {
    OpPassManager &earlyDesignManager = manager.nest<sim::SimDesignOp>();
    earlyDesignManager.addPass(createTalosSimSymbolDCEPass());
  }
  // Coverage owns module-level schema metadata, so run it at the module
  // anchor after the nested early DCE has completed. A nested pass must not
  // mutate its parent operation.
  manager.addPass(createTalosSimPrepareSAIFPass());
  manager.addPass(createTalosSimPrepareCoveragePass());
  // Prepared virtual calls expose all compatible targets as symbol edges.
  // Once DCE removes unused method families, compact their vtable slots before
  // those call contracts are lowered to executable dispatch operations.
  TalosSimDevirtualizeClassCallsPassOptions earlyDevirtualizeOptions;
  earlyDevirtualizeOptions.preserveAllMethods = !earlySymbolDCE;
  manager.nest<sim::SimDesignOp>().addPass(
      createTalosSimDevirtualizeClassCallsPass(
          std::move(earlyDevirtualizeOptions)));
  // Freeze after DCE and dispatch preparation, before any nested function
  // worker can replace a sibling function's attribute dictionary.
  manager.addPass(createTalosSimPrepareUnitLoweringPass());
  auto addEarlyCleanup = [](OpPassManager &functionManager) {
    functionManager.addPass(createTalosCanonicalizePass());
    functionManager.addPass(createCSEPass());
    // Promote direct local cells. Keep aggregate field accesses addressable;
    // native lowering exposes them to LLVM's target-aware SROA pipeline.
    functionManager.addPass(createMem2Reg());
    functionManager.addPass(createTalosCanonicalizePass());
    functionManager.addPass(createCSEPass());
  };
  auto addDesignMaterialization = [&](OpPassManager &designManager) {
    if (vpiMode != "off") {
      designManager.addPass(createTalosSimMaterializeVPIClassDispatchPass());
      if (instrumentVPIFrames && vpiMode == "full")
        designManager.addPass(createTalosSimInstrumentVPIFramesPass());
    }
    designManager.addPass(createTalosSimMaterializeClockedSamplesPass());
    TalosSimMaterializeTriggeredStatesPassOptions events;
    events.closedEvents = closedModel && vpiMode == "off";
    designManager.addPass(createTalosSimMaterializeTriggeredStatesPass(events));
  };
  OpPassManager *loweredDesignManager = &manager.nest<sim::SimDesignOp>();
  {
    OpPassManager cleanup(sim::SimFuncOp::getOperationName());
    if (!enableUPF)
      addEarlyCleanup(cleanup);
    loweredDesignManager->nest<sim::SimFuncOp>().addPass(
        simlowering::createLowerUnitPass(std::move(cleanup)));
  }
  loweredDesignManager->addPass(createTalosSimMergeUnitOutlinesPass());
  loweredDesignManager->addPass(createTalosSimMaterializeSampledCallsPass());
  // A wait's subroutines report what they read (IEEE 1800-2023 9.4.2).
  loweredDesignManager->addPass(createTalosSimReportCalleeReadsPass());
  if (enableUPF) {
    // These materializers consume the frozen parent UnitLoweringInputs. Run
    // them before a modifying module pass invalidates that analysis, and
    // include their generated bodies in the first publication scan.
    addDesignMaterialization(*loweredDesignManager);
    // IEEE 1801-2018 6.50: preserve q=A;save=1;q=B before the first
    // canonicalization/CSE/mem2reg. A module anchor sees fully lowered sibling
    // bodies without racing parallel function workers. Ordinary compilation
    // keeps its original fused function pipeline above.
    manager.addPass(createPrepareUPFSnapshotPublicationsPass());
    loweredDesignManager = &manager.nest<sim::SimDesignOp>();
    addEarlyCleanup(loweredDesignManager->nest<sim::SimFuncOp>());
  } else {
    addDesignMaterialization(*loweredDesignManager);
  }
#ifdef TALOS_ENABLE_Z3
  // Exact random solves sample a plan compiled from their residual program.
  // Fork branches and other outlined bodies have joined the design by now.
  loweredDesignManager->nest<sim::SimFuncOp>().addPass(
      createTalosSimCompileRandomPlansPass());
#endif
  // Unit lowering has made any waveform dump visible to the pruning pass.
  if (pruneVPIInventory && vpiMode == "off")
    loweredDesignManager->addPass(createTalosSimPruneVPIInventoryPass());
  if (enableUPF) {
    ElaborateUPFPassOptions upfOptions;
    upfOptions.preserveVPIStorage = vpiMode != "off";
    manager.addPass(createElaborateUPFPass(upfOptions));
    // Elaboration creates supply monitors and other executable writers. The
    // persistent marker requests a rescan even after UPF declarations vanish.
    manager.addPass(createPrepareUPFSnapshotPublicationsPass());
  }
  OpPassManager &designManager = manager.nest<sim::SimDesignOp>();
  designManager.addPass(createTalosSimPrivateArgumentCopiesPass());
  designManager.addPass(createTalosSimPruneAssignedContainersPass());
  designManager.addPass(createTalosSimFindReadOnlyConditionsPass());
  designManager.addPass(createTalosSimReportMonitorReadsPass());
  if (optLevel > 0)
    designManager.addPass(createTalosSimDevirtualizeClassCallsPass());
  if (closedModel && vpiMode == "off")
    designManager.addPass(createTalosSimSpecializeWaitsPass());
  // Graph metadata does not participate in symbol liveness. Complete all
  // symbol pruning before graph construction so its nested references can
  // never become stale.
  designManager.addPass(createTalosSimSymbolDCEPass());
  designManager.addPass(createTalosSimResolveCallerRegionsPass());
  designManager.addPass(createTalosSimPruneUnusedInitializationBindingsPass());
  TalosSimSCCPPassOptions firstSCCPOptions;
  firstSCCPOptions.vpi = vpiMode.str();
  designManager.addPass(createTalosSimSCCPPass(std::move(firstSCCPOptions)));
  {
    OpPassManager &functionManager = designManager.nest<sim::SimFuncOp>();
    functionManager.addPass(createTalosCanonicalizePass());
    functionManager.addPass(createCSEPass());
  }

  TalosSimInlinePassOptions inlineOptions;
  inlineOptions.optLevel = optLevel;
  // IEEE 1800-2023 37.12, 37.43: only VPI can observe a task's frame.
  inlineOptions.synchronousTasks = vpiMode == "off";
  designManager.addPass(createTalosSimInlinePass(std::move(inlineOptions)));
  // A wait that reads its own automatics takes their values, so they stop
  // escaping into runtime boxes before the promotion below.
  designManager.addPass(createTalosSimCaptureObserverValuesPass());
  // A local passed to a function's ref formal stops escaping the same way:
  // the function takes its value and returns the final one. VPI frames show
  // the source frames (37.43), so this needs VPI off.
  if (vpiMode == "off")
    designManager.addPass(createTalosSimCopyRefArgumentsPass());
  {
    OpPassManager &functionManager = designManager.nest<sim::SimFuncOp>();
    // IEEE 1800-2023 6.21: inlining removes local-reference escapes without
    // changing automatic initialization or lifetime. Expose whole-value
    // updates before promoting newly private cells (7.4.6, 11.5.1).
    functionManager.addPass(createTalosCanonicalizePass());
    functionManager.addPass(createMem2Reg());
    functionManager.addPass(createTalosCanonicalizePass());
    functionManager.addPass(createCSEPass());
  }
  if (optLevel > 0)
    designManager.addPass(createTalosSimDevirtualizeClassCallsPass());
  TalosSimSCCPPassOptions secondSCCPOptions;
  secondSCCPOptions.vpi = vpiMode.str();
  designManager.addPass(createTalosSimSCCPPass(std::move(secondSCCPOptions)));
  {
    OpPassManager &functionManager = designManager.nest<sim::SimFuncOp>();
    functionManager.addPass(createTalosCanonicalizePass());
    functionManager.addPass(createCSEPass());
  }
  if (optLevel > 0)
    designManager.addPass(createTalosSimEliminateDeadBoundariesPass());
  else
    // Even -O0 must not preserve unused values across native ABI boundaries:
    // a dead wide task argument becomes a giant LLVM value in every spawn and
    // activation wrapper. Keep result/call elimination optimization-gated,
    // but always run the semantics-preserving argument-only analysis.
    designManager.addPass(createTalosSimEliminateDeadCapturesPass());
  {
    OpPassManager &functionManager = designManager.nest<sim::SimFuncOp>();
    // A bounds test that a loop decides would make a process look like one
    // that reads its own output to the port aliasing below.
    if (optLevel > 0)
      functionManager.addPass(createTalosSimFoldSelectionTestsPass());
    functionManager.addPass(createTalosCanonicalizePass());
    functionManager.addPass(createCSEPass());
  }
  designManager.addPass(createTalosSimSymbolDCEPass());
  // Here a wait still names the variables of the source. Later an alias or a
  // forwarded copy can put a variable that the process writes in the place of
  // another one, whose changes do wake the process.
  TalosSimPruneOwnUpdateWaitsPassOptions waitOptions;
  waitOptions.vpi = vpiMode.str();
  designManager.addPass(
      createTalosSimPruneOwnUpdateWaitsPass(std::move(waitOptions)));

  if (optLevel > 0 && (vpiMode == "off" || vpiMode == "read")) {
    // IEEE 1800-2023 23.3.3/4.9.6/4.7: an invisible single-driver port
    // connection may update its sink with the source write itself. Share the
    // storage before clock extraction sees clock ports, then drop the copies.
    TalosSimAliasPortConnectionsPassOptions aliasOptions;
    aliasOptions.vpi = vpiMode.str();
    designManager.addPass(
        createTalosSimAliasPortConnectionsPass(std::move(aliasOptions)));
    if (vpiMode == "off")
      designManager.addPass(createTalosSimSymbolDCEPass());
    // IEEE 1800-2023 10.3.2/4.9.1/4.7/6.6.1: readers may evaluate a pure
    // single-driver continuous assignment themselves (see the pass).
    if (vpiMode == "off" && forwardCopies != "off") {
      TalosSimForwardCopyProcessesPassOptions forwardOptions;
      forwardOptions.census = forwardCopies == "census";
      forwardOptions.closedModel = closedModel;
      designManager.addPass(
          createTalosSimForwardCopyProcessesPass(std::move(forwardOptions)));
      designManager.addPass(createTalosSimSymbolDCEPass());
    }
  }

  if (optLevel > 0) {
    // IEEE 1800-2023 27.4/10.3.2/4.7/6.6.1: the per-slice continuous
    // assignments of one net (generate loops) run as one process with one
    // driver, in word operations where the slices are bit lanes.
    TalosSimCoalesceContinuousDriversPassOptions coalesceOptions;
    coalesceOptions.vpi = vpiMode.str();
    designManager.addPass(createTalosSimCoalesceContinuousDriversPass(
        std::move(coalesceOptions)));
  }

  if (optLevel > 0) {
    TalosSimExtractPeriodicClocksPassOptions periodicOptions;
    periodicOptions.vpi = vpiMode.str();
    designManager.addPass(
        createTalosSimExtractPeriodicClocksPass(std::move(periodicOptions)));
    designManager.addPass(createTalosSimNarrowMonitorReadsPass());
  }

  // Make continuation-frame state explicit before freezing whole-program
  // summaries. Threading can rematerialize pointer-free constants in resume
  // blocks, which is an executable CFG change and therefore must precede the
  // persistent compute graph.
  if (optLevel > 0) {
    // Two-state unique/priority checks and case defaults that no value of
    // their small inputs can reach (IEEE 1800-2023 12.4.2, 12.5.3), before
    // storage propagation sees which deferred-report epochs stay unarmed.
    designManager.nest<sim::SimFuncOp>().addPass(
        createTalosSimFoldSmallDomainsPass());
    TalosSimPropagateInitializedStoragePassOptions initializedStorageOptions;
    initializedStorageOptions.vpi = vpiMode.str();
    designManager.addPass(createTalosSimPropagateInitializedStoragePass(
        std::move(initializedStorageOptions)));
    // The report evaluators of decided checks are spawned no more.
    designManager.addPass(createTalosSimSymbolDCEPass());
    TalosSimSimplifyBodiesPassOptions simplifyOptions;
    simplifyOptions.vpi = vpiMode.str();
    designManager.addPass(createTalosSimSimplifyBodiesPass(simplifyOptions));
    auto &functions = designManager.nest<sim::SimFuncOp>();
    functions.addPass(createTalosCanonicalizePass());
    functions.addPass(createMem2Reg());
    functions.addPass(createCSEPass());
  }
  {
    OpPassManager &functionManager = designManager.nest<sim::SimFuncOp>();
    if (optLevel > 0) {
      // Replicate small complete nests before four-state expansion inflates
      // their size. IEEE 1800-2023 4.6/12.7.1: preserve every statement and
      // induction step in order; only a proved finite recurrence is eligible.
      if (optLevel >= 3)
        functionManager.addPass(createTalosSimUnrollBoundedLoopsPass());
      functionManager.addPass(createTalosCanonicalizePass());
      functionManager.addPass(createCSEPass());
    }
  }
  if (optLevel >= 3) {
    // Replication can expose constants through CFG arguments that ordinary
    // canonicalization cannot propagate. Remove the resulting dead branches
    // before effect summaries and compute-fusion admission inspect the body.
    TalosSimSCCPPassOptions cleanupOptions;
    cleanupOptions.vpi = vpiMode.str();
    designManager.addPass(createTalosSimSCCPPass(std::move(cleanupOptions)));
    auto &functions = designManager.nest<sim::SimFuncOp>();
    functions.addPass(createTalosCanonicalizePass());
    functions.addPass(createCSEPass());
  }
  if (optLevel > 0) {
    TalosSimSimplifyBodiesPassOptions simplifyOptions;
    simplifyOptions.vpi = vpiMode.str();
    designManager.addPass(createTalosSimSimplifyBodiesPass(simplifyOptions));
    auto &functions = designManager.nest<sim::SimFuncOp>();
    functions.addPass(createTalosCanonicalizePass());
    functions.addPass(createMem2Reg());
    functions.addPass(createCSEPass());
  }
  if (optLevel >= 3) {
    TalosSimRefineContinuousSensitivityPassOptions sensitivityOptions;
    sensitivityOptions.vpi = vpiMode.str();
    designManager.addPass(createTalosSimRefineContinuousSensitivityPass(
        std::move(sensitivityOptions)));
  }
  {
    auto &functions = designManager.nest<sim::SimFuncOp>();
    // Finish executable simplification before making continuation liveness
    // explicit. Canonicalization after threading can remove forwarded live
    // values and change admission when the frame planner threads them again.
    // Record the remaining loop proofs before those new arguments obscure
    // the induction shape, then freeze the complete suspension operands.
    functions.addPass(createTalosSimMarkBoundedLoopsPass());
    TalosSimThreadSuspensionPassOptions threadingOptions;
    threadingOptions.specializeHandleTails = optLevel >= 3;
    threadingOptions.evalSchedule = evalSchedule;
    functions.addPass(createTalosSimThreadSuspensionPass(threadingOptions));
  }

  if (optLevel > 0)
    designManager.addPass(createTalosSimMaterializeClockedControlPass());

  TalosSimBuildComputeGraphPassOptions graphOptions;
  graphOptions.workers = workers;
  graphOptions.vpi = vpiMode.str();
  graphOptions.pruneEffectFree = optLevel > 0;
  designManager.addPass(
      createTalosSimBuildComputeGraphPass(std::move(graphOptions)));
  // Bound code growth in generated gate cohorts by forming bounded region
  // kernels even at O0.
  {
    TalosSimFuseComputeFragmentsPassOptions primitiveFusionOptions;
    primitiveFusionOptions.bodyFusion = true;
    primitiveFusionOptions.primitiveOnly = true;
    primitiveFusionOptions.maxStraightLineMembers = 16;
    designManager.addPass(createTalosSimFuseComputeFragmentsPass(
        std::move(primitiveFusionOptions)));
    // Early evaluator copies retain accesses from actors subsequently fused
    // away, preventing private-state proofs on the final kernel. Clone only
    // after the last fusion round; O0 has no later round.
    TalosSimMaterializeComputeFusionPassOptions materializeOptions;
    materializeOptions.materializeEvalBodies = optLevel == 0;
    // Choosing a terminating legal Active interleaving is useful at every
    // optimization level. O3 performs it with the later statement-SCC plan;
    // lower levels use this existing materialization boundary.
    materializeOptions.interleaveRearms = optLevel < 3;
    materializeOptions.handoffBodies = evalHandoffs;
    designManager.addPass(createTalosSimMaterializeComputeFusionPass(
        std::move(materializeOptions)));
    if (optLevel < 3) {
      TalosSimThreadSuspensionPassOptions preemptionFrames;
      preemptionFrames.activePreemptionsOnly = true;
      designManager.nest<sim::SimFuncOp>().addPass(
          createTalosSimThreadSuspensionPass(preemptionFrames));
    }
    if (optLevel == 0)
      designManager.addPass(createTalosSimExpandManagedSelectsPass());
    TalosSimBuildComputeGraphPassOptions primitiveGraphOptions;
    primitiveGraphOptions.workers = workers;
    primitiveGraphOptions.vpi = vpiMode.str();
    primitiveGraphOptions.pruneEffectFree = optLevel > 0;
    designManager.addPass(createTalosSimBuildCurrentComputeGraphPass(
        std::move(primitiveGraphOptions)));
  }
  if (optLevel > 0) {
    if (optLevel >= 3 && vpiMode == "off") {
      // IEEE 1800-2023 9.4.2: reshape `always @(list)` blocks body-first
      // with an armed bit, so that clocked kernel fusion sees the armed
      // blocks and their arming copies, and statement planning can schedule
      // them.
      designManager.addPass(createTalosSimArmEventCombinationalPass());
      TalosSimBuildComputeGraphPassOptions armedGraphOptions;
      armedGraphOptions.workers = workers;
      armedGraphOptions.vpi = vpiMode.str();
      armedGraphOptions.pruneEffectFree = true;
      designManager.addPass(createTalosSimBuildCurrentComputeGraphPass(
          std::move(armedGraphOptions)));
    }
    if ((vpiMode == "off" || (closedModel && vpiMode == "read")) &&
        clockedKernels != "off") {
      // IEEE 1800-2023 4.3/4.5/4.7: run each clock edge's processes as one
      // activation and store NBAs that nothing can observe early directly.
      TalosSimFuseClockedKernelsPassOptions kernelOptions;
      kernelOptions.defer = clockedKernels == "deferred";
      designManager.addPass(
          createTalosSimFuseClockedKernelsPass(std::move(kernelOptions)));
      TalosSimBuildComputeGraphPassOptions clockedGraphOptions;
      clockedGraphOptions.workers = workers;
      clockedGraphOptions.vpi = vpiMode.str();
      clockedGraphOptions.pruneEffectFree = optLevel > 0;
      designManager.addPass(createTalosSimBuildCurrentComputeGraphPass(
          std::move(clockedGraphOptions)));
    }
    if (observedKernels) {
      // IEEE 1800-2023 4.4.2.5, 4.7: resume every Observed waiter of one
      // clock edge, such as the concurrent assertions on that clock, once.
      designManager.addPass(createTalosSimFuseObservedProcessesPass());
      TalosSimBuildComputeGraphPassOptions observedGraphOptions;
      observedGraphOptions.workers = workers;
      observedGraphOptions.vpi = vpiMode.str();
      observedGraphOptions.pruneEffectFree = optLevel > 0;
      designManager.addPass(createTalosSimBuildCurrentComputeGraphPass(
          std::move(observedGraphOptions)));
    }
    if (optLevel >= 3) {
      PlanCombinationalStatementsPassOptions statementOptions;
      statementOptions.componentSections = true;
      designManager.addPass(
          createPlanCombinationalStatementsPass(std::move(statementOptions)));
      TalosSimMaterializeComputeFusionPassOptions materializeOptions;
      materializeOptions.materializeEvalBodies = false;
      materializeOptions.interleaveRearms = true;
      materializeOptions.handoffBodies = evalHandoffs;
      designManager.addPass(createTalosSimMaterializeComputeFusionPass(
          std::move(materializeOptions)));
      TalosSimThreadSuspensionPassOptions preemptionFrames;
      preemptionFrames.activePreemptionsOnly = true;
      designManager.nest<sim::SimFuncOp>().addPass(
          createTalosSimThreadSuspensionPass(preemptionFrames));
      TalosSimBuildComputeGraphPassOptions statementGraphOptions;
      statementGraphOptions.workers = workers;
      statementGraphOptions.vpi = vpiMode.str();
      statementGraphOptions.pruneEffectFree = optLevel > 0;
      designManager.addPass(createTalosSimBuildCurrentComputeGraphPass(
          std::move(statementGraphOptions)));
    }
    TalosSimFuseComputeFragmentsPassOptions bodyFusionOptions;
    bodyFusionOptions.bodyFusion = true;
    designManager.addPass(
        createTalosSimFuseComputeFragmentsPass(std::move(bodyFusionOptions)));
    TalosSimMaterializeComputeFusionPassOptions finalMaterializeOptions;
    finalMaterializeOptions.handoffBodies = evalHandoffs;
    designManager.addPass(createTalosSimMaterializeComputeFusionPass(
        std::move(finalMaterializeOptions)));
    // The first inliner runs before graph construction. Body materialization
    // then creates new hot callers and new specialization opportunities, so
    // run the same identity-preserving simulation inliner once more before
    // freezing the final graph. Non-private callable symbols remain present;
    // process, hierarchy, descriptor, and VPI identities are not code bodies.
    TalosSimInlinePassOptions fusedInlineOptions;
    fusedInlineOptions.optLevel = optLevel;
    if (optLevel >= 3) {
      fusedInlineOptions.tinyCost = 64;
      fusedInlineOptions.specializationCost = 192;
      fusedInlineOptions.callerGrowthPercent = 100;
      fusedInlineOptions.callerGrowthConstant = 256;
      fusedInlineOptions.designGrowthPercent = 10;
      fusedInlineOptions.designGrowthConstant = 1024;
      fusedInlineOptions.maxIterations = 2;
    }
    designManager.addPass(
        createTalosSimInlinePass(std::move(fusedInlineOptions)));
    designManager.addPass(createLocalizePrivateEvalStoragePass());
    // Localization creates slots after the early mem2reg passes. Destructure
    // and promote them before rebuilding effects and the final compute graph;
    // canonical actors must retain their frozen continuation operands.
    designManager.addPass(createPromoteEvalStoragePass());
    // No later pass canonicalizes the bodies of processes, which would restore
    // the selects.
    designManager.addPass(createTalosSimExpandManagedSelectsPass());
    TalosSimBuildComputeGraphPassOptions fusedGraphOptions;
    fusedGraphOptions.workers = workers;
    fusedGraphOptions.vpi = vpiMode.str();
    fusedGraphOptions.pruneEffectFree = optLevel > 0;
    // Body fusion removes the graph exactly when it changes executable CFG.
    // If no candidate materialized, the late inliner is also a no-op and the
    // already verified graph remains authoritative.
    designManager.addPass(createTalosSimBuildCurrentComputeGraphPass(
        std::move(fusedGraphOptions)));
    designManager.addPass(createTalosSimMaterializeGraphRegionsPass());
    designManager.addPass(createTalosSimFuseComputeFragmentsPass());
  }
  bool specialize = staticSpecialization == "on" ||
                    (staticSpecialization == "auto" && optLevel >= 2);
  if (specialize) {
    designManager.addPass(createTalosSimSpecializeStaticStateNBAPass());
    designManager.addPass(createTalosSimPlanStaticSuperstepPass());
  }
  manager.addPass(createTalosSimFinalizePass());
}

void buildTalosToSimulationPipeline(
    OpPassManager &manager, uint32_t workers, StringRef vpiMode,
    uint32_t optLevel, StringRef staticSpecialization, bool earlySymbolDCE,
    StringRef clockedKernels, StringRef forwardCopies, bool enableUPF,
    bool pruneVPIInventory, bool closedModel, bool observedKernels,
    bool evalHandoffs, bool bytecode, bool evalSchedule) {
  buildTalosToSimulationPipelineImpl(
      manager, workers, vpiMode, optLevel, staticSpecialization, earlySymbolDCE,
      clockedKernels, false, forwardCopies, enableUPF, pruneVPIInventory,
      closedModel, observedKernels, evalHandoffs, bytecode, evalSchedule);
}

void buildTalosToSimulationPipeline(OpPassManager &manager) {
  buildTalosToSimulationPipeline(manager, 1, "off", 3, "auto", true);
}

void buildTalosToSimulationPipeline(OpPassManager &manager, uint32_t workers,
                                    StringRef vpiMode) {
  buildTalosToSimulationPipeline(manager, workers, vpiMode, 3, "auto", true);
}

void buildTalosToSimulationPipeline(OpPassManager &manager, uint32_t workers,
                                    StringRef vpiMode, uint32_t optLevel) {
  buildTalosToSimulationPipeline(manager, workers, vpiMode, optLevel, "auto",
                                 true);
}

void registerTalosToSimulationPipeline() {
  PassPipelineRegistration<TalosToSimulationPipelineOptions>(
      "lower-talos-to-sim",
      "Lower elaborated talos.sv semantic IR to isolated simulation SSA",
      [](OpPassManager &manager,
         const TalosToSimulationPipelineOptions &options) {
        buildTalosToSimulationPipelineImpl(
            manager, options.workers.getValue(), options.vpi.getValue(),
            options.optLevel.getValue(),
            options.staticSpecialization.getValue(),
            options.earlySymbolDCE.getValue(),
            options.clockedKernels.getValue(),
            options.instrumentVPIFrames.getValue(),
            options.forwardCopies.getValue(), options.upf.getValue(),
            /*pruneVPIInventory=*/false, /*closedModel=*/false,
            options.observedKernels.getValue(), options.evalHandoffs.getValue(),
            /*bytecode=*/false, /*evalSchedule=*/false);
      });
}

} // namespace talos
