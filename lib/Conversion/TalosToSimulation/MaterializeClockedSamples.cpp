//===- MaterializeClockedSamples.cpp - Deferred clock samplers ------------===//

#include "Detail.h"
#include "UnitLoweringInputs.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

#include "talos/Conversion/TalosToSimulation.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallBitVector.h"
#include "llvm/ADT/StringMap.h"

#include <optional>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMMATERIALIZECLOCKEDSAMPLESPASS
#include "talos/Conversion/Passes.h.inc"

namespace {

/// A process that publishes the sample of one clocking input: it waits for the
/// clocking event and then stores the sample.
struct SamplePublisher {
  sim::SimFuncOp function;
  Block *publish;
  /// The clocking block, and the clock edge that samples the input.
  std::string event;
};

std::optional<SamplePublisher>
matchSamplePublisher(sim::SimFuncOp function,
                     const llvm::DenseMap<int64_t, StringAttr> &sampleBlocks) {
  if (function.getBody().empty() || function.getNumArguments() == 0)
    return std::nullopt;
  Operation *suspend = nullptr;
  for (Block &block : function.getBody())
    if (isa<sim::SimSuspendEdgeOp, sim::SimSuspendEventOp,
            sim::SimSuspendObserveOp>(block.getTerminator())) {
      if (suspend)
        return std::nullopt;
      suspend = block.getTerminator();
    }
  auto region =
      suspend ? suspend->getAttrOfType<sim::EventRegionAttr>("resume_region")
              : sim::EventRegionAttr{};
  if (!region || region.getValue() != sim::EventRegion::ObservedEnd ||
      suspend->getNumSuccessors() != 1)
    return std::nullopt;
  Block *publish = suspend->getSuccessor(0);
  auto loop = dyn_cast<cf::BranchOp>(publish->getTerminator());
  if (!loop || loop.getDest() != suspend->getBlock() ||
      publish->getNumArguments() != 0)
    return std::nullopt;
  // A sampler that waits for the end of the region stores no sample.
  Value published = function.getArguments().back();
  if (llvm::none_of(publish->getOps<sim::SimRefStoreOp>(),
                    [&](sim::SimRefStoreOp store) {
                      return store.getReference() == published;
                    }))
    return std::nullopt;
  // The block can run in another process only if it computes all it uses.
  Block *entry = &function.getBody().front();
  for (Operation &operation : *publish)
    for (Value operand : operation.getOperands())
      if (operand.getParentBlock() != publish &&
          !(isa<BlockArgument>(operand) && operand.getParentBlock() == entry))
        return std::nullopt;
  DictionaryAttr attrs =
      function.getArgAttrDict(function.getNumArguments() - 1);
  auto descriptor =
      attrs
          ? attrs.getAs<IntegerAttr>(sim::metadata::DescriptorId::getNameStr())
          : IntegerAttr{};
  auto block =
      descriptor ? sampleBlocks.lookup(descriptor.getInt()) : StringAttr{};
  if (!block)
    return std::nullopt;
  std::string event;
  llvm::raw_string_ostream stream(event);
  stream << block.getValue() << '\n';
  if (auto edge = dyn_cast<sim::SimSuspendEdgeOp>(suspend))
    stream << static_cast<uint32_t>(edge.getEdge());
  else
    stream << suspend->getName();
  return SamplePublisher{function, publish, std::move(event)};
}

/// Orders the processes that resume at the end of the Observed region, which
/// run in the order of their creation, after those that update what they read:
/// a #0 sample of an input of another clocking block or the publication of a
/// sample takes the value of this clocking event (IEEE 1800-2023 14.13).
void orderEndSamplers(SmallVectorImpl<sim::SimFuncOp> &samplers,
                      SymbolTable &symbols) {
  auto resumesAtEnd = [](sim::SimFuncOp sampler) {
    return llvm::any_of(sampler.getBody(), [](Block &block) {
      auto region = block.getTerminator()->getAttrOfType<sim::EventRegionAttr>(
          "resume_region");
      return region && region.getValue() == sim::EventRegion::ObservedEnd;
    });
  };
  llvm::DenseMap<int64_t, SmallVector<unsigned, 1>> writers;
  SmallVector<llvm::SetVector<int64_t>> reads(samplers.size());
  for (auto [index, sampler] : llvm::enumerate(samplers)) {
    llvm::SetVector<Operation *> functions;
    functions.insert(sampler);
    for (unsigned next = 0; next != functions.size(); ++next)
      functions[next]->walk([&](Operation *nested) {
        if (auto update = dyn_cast<sim::SimClockedSampleUpdateOp>(nested))
          writers[update.getId()].push_back(index);
        else if (auto read = dyn_cast<sim::SimClockedSampleReadOp>(nested))
          reads[index].insert(read.getId());
        else if (auto call = dyn_cast<sim::SimCallOp>(nested))
          if (Operation *callee = symbols.lookup(call.getCallee()))
            functions.insert(callee);
      });
  }
  SmallVector<sim::SimFuncOp> ordered;
  llvm::SmallBitVector visited(samplers.size());
  for (auto [index, sampler] : llvm::enumerate(samplers))
    if (!resumesAtEnd(sampler)) {
      visited.set(index);
      ordered.push_back(sampler);
    }
  auto visit = [&](auto &self, unsigned index) -> void {
    if (visited.test(index))
      return;
    visited.set(index);
    for (int64_t site : reads[index])
      for (unsigned writer : writers.lookup(site))
        self(self, writer);
    ordered.push_back(samplers[index]);
  };
  for (unsigned index = 0; index != samplers.size(); ++index)
    visit(visit, index);
  samplers.assign(ordered.begin(), ordered.end());
}

/// The clocking event samples all inputs of a clocking block (IEEE 1800-2023
/// 14.13). Publishes the samples of inputs with the same event in one
/// activation of `leader`: what the change of one of them wakes may cause the
/// next clocking event, which must not replace a sample that another has yet to
/// publish.
void mergeSamplePublisher(SamplePublisher &leader, SamplePublisher &publisher) {
  IRMapping mapping;
  mapping.map(publisher.function.getArgument(0),
              leader.function.getArgument(0));
  for (BlockArgument argument :
       publisher.function.getArguments().drop_front()) {
    if (llvm::none_of(argument.getUsers(), [&](Operation *user) {
          return publisher.publish->findAncestorOpInBlock(*user);
        }))
      continue;
    unsigned index = leader.function.getNumArguments();
    (void)leader.function.insertArgument(
        index, argument.getType(),
        publisher.function.getArgAttrDict(argument.getArgNumber()),
        argument.getLoc());
    mapping.map(argument, leader.function.getArgument(index));
  }
  OpBuilder builder(leader.publish->getTerminator());
  for (Operation &operation : publisher.publish->without_terminator())
    builder.clone(operation, mapping);
  publisher.function.erase();
}

class TalosSimMaterializeClockedSamplesPass
    : public impl::TalosSimMaterializeClockedSamplesPassBase<
          TalosSimMaterializeClockedSamplesPass> {
public:
  void runOnOperation() override {
    sim::SimDesignOp design = getOperation();
    auto inputs = getCachedParentAnalysis<simlowering::UnitLoweringInputs>(
        design->getParentOfType<ModuleOp>());
    if (!inputs) {
      design.emitError("clocked sample materialization requires "
                       "talos-sim-prepare-unit-lowering");
      return signalPassFailure();
    }
    if (failed(simlowering::materializeCovergroupClockingSamplers(
            design, inputs->get()))) {
      signalPassFailure();
      return;
    }
    // Functional expressions can call ordinary code units before their
    // constructor/sample helpers exist. Prepare keeps those callees alive
    // through the early SymbolDCE with references on the root. Every semantic
    // call has now become an executable symbol use, so release that temporary
    // inventory before the ordinary post-lowering DCE and inliner.
    for (sim::SimFuncOp function :
         design.getBody().front().getOps<sim::SimFuncOp>())
      cov::remove<cov::RetainedSymbols>(function);
    bool invalid = false;
    // Requests only set attributes, so the design's symbols, indexed at the
    // first request, stay as indexed.
    std::optional<SymbolTable> symbols;
    for (sim::SimFuncOp function :
         design.getBody().front().getOps<sim::SimFuncOp>()) {
      auto propagateObserverRequest = [&](schedule::Field requestName,
                                          schedule::Field targetName,
                                          StringRef kind) {
        auto requests = schedule::get<ArrayAttr>(function, requestName);
        if (!requests)
          return;
        bool requestInvalid = false;
        for (Attribute request : requests) {
          auto evaluatorRef = dyn_cast<FlatSymbolRefAttr>(request);
          if (!evaluatorRef) {
            function.emitError()
                << "concurrent " << kind
                << " observer request is not a flat symbol reference";
            requestInvalid = invalid = true;
            continue;
          }
          if (!symbols)
            symbols.emplace(design);
          auto evaluator =
              symbols->lookup<sim::SimFuncOp>(evaluatorRef.getAttr());
          if (!evaluator) {
            function.emitError()
                << "concurrent " << kind << " observer evaluator "
                << evaluatorRef << " is missing";
            requestInvalid = invalid = true;
            continue;
          }
          schedule::set(evaluator, targetName,
                        UnitAttr::get(design.getContext()));
          ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
              evaluator, UnitAttr::get(design.getContext()));
        }
        if (!requestInvalid)
          schedule::remove(function, requestName);
      };
      propagateObserverRequest(
          simlowering::concurrentCancelObserverRequestAttrName,
          ::talos::schedule::Field::ConcurrentCancelObserver, "cancel");
      propagateObserverRequest(
          simlowering::concurrentAbortObserverRequestAttrName,
          ::talos::schedule::Field::ConcurrentAbortObserver, "abort");
    }
    if (invalid) {
      signalPassFailure();
      return;
    }

    sim::SimFuncOp root;
    struct ClockingOutputTracker {
      Type type;
      DictionaryAttr capture;
      uint64_t width;
      sim::EdgeKind edge;
      Location location;
    };
    SmallVector<ClockingOutputTracker> clockingOutputTrackers;
    llvm::DenseSet<Attribute> clockingOutputTrackerKeys;
    llvm::StringMap<SmallVector<sim::SimFuncOp, 2>> planGroups;
    for (sim::SimFuncOp function :
         design.getBody().front().getOps<sim::SimFuncOp>()) {
      if (function.getEntryKind() == sim::EntryKind::RootInitializer)
        root = function;
      auto trackClock = [&](auto current) {
        Type type = current.getClock().getType();
        if (!isa<sim::RefType, sim::NetType>(type)) {
          current.emitError(
              "static clocking-output tracker requires storage or net clock");
          invalid = true;
          return;
        }
        // A query through a virtual interface may name the clock of any
        // instance; track each one from time zero (IEEE 1800-2023 14.16).
        // Another clock may be a part of a variable that a modport expression
        // names (25.5.4).
        auto argument = dyn_cast<BlockArgument>(current.getClock());
        DictionaryAttr view =
            argument && argument.getOwner() == &function.getBody().front()
                ? function.getArgAttrDict(argument.getArgNumber())
                : DictionaryAttr{};
        if (view &&
            !view.contains(sim::metadata::DescriptorRootType::getNameStr()))
          view = {};
        OpBuilder attrBuilder(design.getContext());
        for (int64_t descriptor : current.getDescriptors()) {
          DictionaryAttr capture =
              view ? view
                   : simlowering::captureMetadata(
                         attrBuilder,
                         isa<sim::NetType>(type) ? sim::CaptureKind::Net
                                                 : sim::CaptureKind::Storage,
                         descriptor);
          Attribute key = ArrayAttr::get(
              design.getContext(),
              {TypeAttr::get(type), capture,
               IntegerAttr::get(IntegerType::get(design.getContext(), 64),
                                current.getWidth()),
               IntegerAttr::get(IntegerType::get(design.getContext(), 32),
                                static_cast<uint32_t>(current.getEdge()))});
          if (!clockingOutputTrackerKeys.insert(key).second)
            continue;
          clockingOutputTrackers.push_back({type, capture, current.getWidth(),
                                            current.getEdge(),
                                            current.getLoc()});
        }
      };
      function.walk(
          [&](sim::SimClockingOutputCurrentOp current) { trackClock(current); });
      function.walk([&](sim::SimClockingBlockEventPendingOp pending) {
        trackClock(pending);
      });
      function.walk([&](sim::SimClockingBlockEventOccurredOp occurred) {
        trackClock(occurred);
      });
      auto plan =
          ::talos::schedule::get<::talos::schedule::Field::ClockedSamplePlan>(
              function);
      auto key = plan ? plan.getKey() : StringAttr{};
      if (key)
        planGroups[key.getValue()].push_back(function);
    }
    if (invalid) {
      signalPassFailure();
      return;
    }
    if (planGroups.empty() && clockingOutputTrackers.empty())
      return;
    if (!root || root.getBody().empty() ||
        !root.getBody().front().getTerminator()) {
      design.emitError("alternate-clock samplers require one root initializer");
      signalPassFailure();
      return;
    }

    SmallVector<StringRef> keys;
    keys.reserve(planGroups.size());
    for (const auto &entry : planGroups)
      keys.push_back(entry.getKey());
    llvm::sort(keys);

    OpBuilder rootBuilder(root.getBody().front().getTerminator());
    Value context = root.getBody().front().getArgument(0);
    for (const ClockingOutputTracker &tracker : clockingOutputTrackers) {
      FailureOr<Value> clock = simlowering::bindSignalCapture(
          rootBuilder, tracker.location, tracker.type, tracker.capture,
          context);
      if (failed(clock))
        return signalPassFailure();
      sim::SimClockingOutputTrackOp::create(
          rootBuilder, tracker.location, *clock, tracker.edge, tracker.width);
    }
    if (planGroups.empty())
      return;
    // A sampler waits before any other process runs, so that it also samples
    // at a clocking event of time zero (IEEE 1800-2023 14.13).
    auto spawns = root.getBody().front().getOps<sim::SimSpawnOp>();
    if (!spawns.empty())
      rootBuilder.setInsertionPoint(*spawns.begin());
    llvm::DenseMap<int64_t, StringAttr> sampleBlocks;
    for (auto storage :
         design.getBody().front().getOps<sim::SimStorageDeclOp>())
      if (auto block = sim::get<sim::metadata::ClockingSampleBlock>(storage))
        sampleBlocks[storage.getId()] = block;
    llvm::StringMap<SamplePublisher> publishers;
    SmallVector<sim::SimFuncOp> samplers;
    OpBuilder declarationBuilder(&design.getBody().front(),
                                 design.getBody().front().begin());
    llvm::DenseMap<uint64_t, Operation *> codeUnitIDs;
    for (sim::SimCodeUnitDeclOp declaration :
         design.getBody().front().getOps<sim::SimCodeUnitDeclOp>())
      codeUnitIDs.try_emplace(declaration.getId(), declaration);
    for (StringRef key : keys) {
      SmallVector<sim::SimFuncOp, 2> &group = planGroups[key];
      llvm::sort(group, [](sim::SimFuncOp lhs, sim::SimFuncOp rhs) {
        return lhs.getSymName() < rhs.getSymName();
      });
      sim::SimFuncOp sampler = group.front();
      auto plan =
          ::talos::schedule::get<::talos::schedule::Field::ClockedSamplePlan>(
              sampler);
      auto id = plan.getId();
      auto hierarchy = plan.getHierarchy();
      if (!id || !id.getValue().isStrictlyPositive() || !hierarchy) {
        sampler.emitError("malformed alternate-clock sample plan");
        invalid = true;
        continue;
      }
      uint64_t codeUnitID = id.getValue().getZExtValue();
      bool compatible = true;
      ArrayRef<sim::SimFuncOp> duplicates(group);
      for (sim::SimFuncOp duplicate : duplicates.drop_front()) {
        auto duplicatePlan =
            ::talos::schedule::get<::talos::schedule::Field::ClockedSamplePlan>(
                duplicate);
        compatible &= duplicate.getFunctionType() == sampler.getFunctionType();
        compatible &= duplicatePlan && duplicatePlan.getId() == id;
        if (duplicate.getNumArguments() == sampler.getNumArguments())
          for (unsigned index = 0; index != sampler.getNumArguments(); ++index)
            compatible &= duplicate.getArgAttrDict(index) ==
                          sampler.getArgAttrDict(index);
      }
      if (!compatible) {
        sampler.emitError()
            << "incompatible duplicate alternate-clock sampler plan '" << key
            << "'";
        invalid = true;
        continue;
      }
      if (std::optional<SamplePublisher> publisher =
              matchSamplePublisher(sampler, sampleBlocks)) {
        auto [leader, first] =
            publishers.try_emplace(publisher->event, *publisher);
        if (!first) {
          for (sim::SimFuncOp duplicate : duplicates.drop_front())
            duplicate.erase();
          mergeSamplePublisher(leader->second, *publisher);
          continue;
        }
      }
      auto [collision, inserted] =
          codeUnitIDs.try_emplace(codeUnitID, sampler.getOperation());
      if (!inserted) {
        sampler.emitError()
            << "alternate-clock sampler code-unit ID collision for plan '"
            << key << "'";
        collision->second->emitRemark("colliding code unit is here");
        invalid = true;
        continue;
      }
      for (sim::SimFuncOp duplicate : duplicates.drop_front())
        duplicate.erase();
      sampler->setAttr("code_unit_id", id);
      ::talos::schedule::remove<::talos::schedule::Field::ClockedSamplePlan>(
          sampler);
      sim::SimCodeUnitDeclOp::create(
          declarationBuilder, sampler.getLoc(), codeUnitID, uint64_t{0},
          sim::EntryKind::Always, hierarchy,
          declarationBuilder.getStringAttr("alternate-clock sampler"),
          declarationBuilder.getUnitAttr());
      samplers.push_back(sampler);
    }
    if (samplers.size() > 1) {
      SymbolTable functions(design);
      orderEndSamplers(samplers, functions);
    }
    for (sim::SimFuncOp sampler : samplers) {
      SmallVector<Value> operands{context};
      for (unsigned index = 1; index < sampler.getNumArguments(); ++index) {
        DictionaryAttr attrs = sampler.getArgAttrDict(index);
        auto kind = attrs ? dyn_cast_or_null<sim::CaptureKindAttr>(attrs.get(
                                sim::metadata::CaptureKind::getNameStr()))
                          : sim::CaptureKindAttr{};
        auto descriptor = attrs ? attrs.getAs<IntegerAttr>(
                                      sim::metadata::DescriptorId::getNameStr())
                                : IntegerAttr{};
        Type type = sampler.getArgumentTypes()[index];
        Value value;
        if (kind && descriptor &&
            (kind.getValue() == sim::CaptureKind::Storage ||
             kind.getValue() == sim::CaptureKind::Net))
          value = simlowering::bindSignalCapture(rootBuilder, sampler.getLoc(),
                                                 type, attrs, context)
                      .value_or(Value{});
        else if (kind && descriptor &&
                 kind.getValue() == sim::CaptureKind::Event)
          value = sim::SimContextEventOp::create(rootBuilder, sampler.getLoc(),
                                                 type, context, descriptor);
        if (!value) {
          sampler.emitError()
              << "alternate-clock sampler argument #" << index
              << " is not a direct storage, net, or event descriptor capture";
          invalid = true;
          break;
        }
        operands.push_back(value);
      }
      if (operands.size() != sampler.getNumArguments())
        continue;
      sim::SimSpawnOp::create(rootBuilder, sampler.getLoc(),
                              sampler.getSymNameAttr(), operands, ArrayAttr{},
                              ArrayAttr{});
    }
    if (invalid)
      signalPassFailure();
  }
};

} // namespace
} // namespace talos
