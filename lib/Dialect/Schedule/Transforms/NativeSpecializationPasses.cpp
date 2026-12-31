#include "../../../Conversion/SimulationToLLVMCoroutine/SimulationToLLVMCoroutinePrivate.h"
#include "../../../Conversion/SimulationToSchedule/NativePipeline.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Dialect/Math/IR/Math.h"
#include "mlir/Dialect/SCF/IR/SCF.h"
#include "talos/Analysis/StorageWriteAnalysis.h"
#include "talos/Dialect/Native/FallbackReport.h"
#include "talos/Dialect/Runtime/RuntimeDialect.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/Transforms/NativeTransforms.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"

using namespace mlir;
namespace talos::detail {
LogicalResult NativePipelineAnalysis::specializeCaptures() {
  if (bytecodeOnly)
    return success();
  if (aotEligibility.isEligible() &&
      failed(specializeNativeAOTCaptures(module, aotEligibility)))
    return failure();

  return success();
}

LogicalResult NativePipelineAnalysis::markCleanNBA() {
  if (bytecodeOnly)
    return success();
  if (failed(markCleanStaticNBAsInGuardedBodies(
          module, guardedAOTSpecialization, staticNBAPlan.siteRoots,
          staticNBAPlan.roots, *stateLayout)))
    return failure();

  return success();
}

LogicalResult NativePipelineAnalysis::specializeEval() {
  if (bytecodeOnly)
    return success();
  // IEEE 1800-2023 10.6.2: a later force/release must retain the current
  // continuous contribution even when the evaluator is presently clean.
  bool hasContinuousStore = false;
  module.walk([&](sim::SimRefStoreOp store) {
    auto kind = store->getParentOfType<sim::SimFuncOp>().getEntryKind();
    hasContinuousStore |= sim::has<sim::metadata::ContinuousStore>(store) ||
                          kind == sim::EntryKind::Continuous ||
                          kind == sim::EntryKind::PortInput ||
                          kind == sim::EntryKind::PortOutput;
  });
  cleanWritableEval =
      evalScheduler && vpi.requiresPublicationGuards() && !hasLanguageOverride;
  stateLayout->directContinuous =
      stateLayout->retainContinuousHistory && directStaticState &&
      vpi.requiresPublicationGuards() && hasContinuousStore;
  if (cleanWritableEval)
    materializeCleanEvalBodies(metadataDesign);
  DenseSet<Operation *> preCheckpointOnlyActors;
  bool explainRuntimeBodies = native::isFallbackReportEnabled(module) &&
                              evalScheduler && useAOT &&
                              !periodicClocks.empty() && metadataDesign;
  if (explainRuntimeBodies) {
    SymbolTable designSymbols(metadataDesign);
    for (sim::SimFuncOp actor :
         metadataDesign.getBody().front().getOps<sim::SimFuncOp>()) {
      auto bodyRef =
          ::talos::schedule::get<::talos::schedule::Field::EvalBody>(actor);
      if (auto body =
              bodyRef ? designSymbols.lookup<sim::SimFuncOp>(bodyRef.getValue())
                      : sim::SimFuncOp{};
          body &&
          ::talos::schedule::has<::talos::schedule::Field::EvalCheckpointOnly>(
              body))
        preCheckpointOnlyActors.insert(actor);
    }
  }
  auto evalStateLayout = cleanWritableEval
                             ? detail::makeCleanEvalStateLayout(*stateLayout)
                             : *stateLayout;
  if (failed(materializeEvalTwoStateVariants(module, metadataDesign,
                                             evalStateLayout, evalScheduler,
                                             aotActorSlotsByCodeUnit)))
    return failure();
  markTiming("schedule ranks, roots, and two-state variants");

  // Active handoff bodies (MaterializeComputeFusion) left their actor and its
  // peers out of the runtime's ranked selection (NativeAOTAnalysis), so the
  // generated evaluator must own every part of it: the actor's first body and
  // each continuation at generated owners, and every peer at an owner. A part
  // that became a runtime checkpoint would run the handoff in the canonical
  // process without that order (IEEE 1800-2023 4.7). Only the generic
  // scheduler can then keep it; packed lowering has not yet emitted static
  // NBA staging, so that fallback is still possible here.
  if (evalScheduler && useAOT && metadataDesign) {
    SymbolTable designSymbols(metadataDesign);
    auto ownedBody = [&](FlatSymbolRefAttr reference) {
      auto body = reference
                      ? designSymbols.lookup<sim::SimFuncOp>(reference.getValue())
                      : sim::SimFuncOp{};
      return body &&
             !::talos::schedule::has<::talos::schedule::Field::EvalCheckpointOnly>(
                 body) &&
             !::talos::schedule::has<evalRuntimeNBARequiredAttr>(body) &&
             !::talos::schedule::has<
                 schedule::metadata::evalUnsupportedCheckpointOwner>(body);
    };
    sim::SimFuncOp broken;
    for (sim::SimFuncOp actor :
         metadataDesign.getBody().front().getOps<sim::SimFuncOp>()) {
      ArrayAttr handoffs =
          ::talos::schedule::get<::talos::schedule::Field::EvalHandoffBodies>(
              actor);
      if (!handoffs)
        continue;
      bool holds =
          aotActorSlotFor(actor) &&
          !aotEligibility.getRuntimeCheckpointActors().contains(actor) &&
          aotBytecodeContinuations.lookup(actor).empty() &&
          ownedBody(
              ::talos::schedule::get<::talos::schedule::Field::EvalBody>(actor)) &&
          llvm::all_of(handoffs, [&](Attribute handoff) {
            return ownedBody(cast<FlatSymbolRefAttr>(handoff));
          });
      actor.walk([&](sim::SimSuspendDelayOp delay) {
        ArrayAttr order =
            ::talos::schedule::get<::talos::schedule::Field::ActivePreemptionAfter>(
                delay);
        if (!order)
          order = ::talos::schedule::get<
              ::talos::schedule::Field::ActivePreemptionRuns>(delay);
        if (!order)
          return;
        for (Attribute raw : order) {
          auto name = dyn_cast<FlatSymbolRefAttr>(raw);
          auto peer = name ? designSymbols.lookup<sim::SimFuncOp>(name.getValue())
                           : sim::SimFuncOp{};
          holds &= peer && aotActorSlotFor(peer) &&
                   (::talos::schedule::has<::talos::schedule::Field::EvalBody>(
                        peer) ||
                    ::talos::schedule::has<
                        ::talos::schedule::Field::EvalFusionGroup>(peer) ||
                    ::talos::schedule::has<schedule::metadata::nativeRegionBody>(
                        peer));
        }
      });
      if (!holds) {
        broken = actor;
        break;
      }
    }
    if (broken) {
      if (detailedTiming)
        llvm::errs() << "partial eval disabled: an Active handoff of "
                     << broken.getSymName()
                     << " has a part outside the generated evaluator\n";
      sim::reportProcessFallback(module, "eval-disabled", "active-handoff-part",
                                 broken, broken.getLoc(), {});
      useAOT = false;
      evalScheduler = false;
      stateLayout->transitionHandlesExact = false;
      stateLayout->transitionHandles.clear();
      staticControl = false;
      staticFanout = false;
      staticNBA = false;
      cleanSuperstep = false;
      staticEvalIsland = false;
      aotBytecodeContinuations.clear();
      return success();
    }
  }

  // An owner that keeps an unguarded runtime leaf cannot join a generated
  // eval closure (see planOwnership). In a partial Auto design the remaining
  // fallback is the generic scheduler, which is still possible here: packed
  // lowering has not yet emitted static NBA staging.
  if (nativeScheduler == schedule::NativeSchedulerMode::Auto && evalScheduler &&
      !aotEligibility.isFullyEligible()) {
    sim::SimFuncOp unsupported;
    sim::forEachDesignOp(metadataDesign, [&](sim::SimFuncOp function) {
      if (::talos::schedule::has<
              schedule::metadata::evalUnsupportedCheckpointOwner>(function))
        unsupported = function;
      return unsupported ? WalkResult::interrupt() : WalkResult::advance();
    });
    if (unsupported) {
      if (detailedTiming)
        llvm::errs() << "partial eval disabled: an eval owner keeps an "
                        "unguarded runtime leaf in "
                     << unsupported.getSymName() << '\n';
      useAOT = false;
      evalScheduler = false;
      stateLayout->transitionHandlesExact = false;
      stateLayout->transitionHandles.clear();
      staticControl = false;
      staticFanout = false;
      staticNBA = false;
      cleanSuperstep = false;
      staticEvalIsland = false;
      aotBytecodeContinuations.clear();
    }
  }

  // Activations whose cold runtime leaves (such as DPI imports) could not be
  // isolated behind a fast-path probe became EvalCheckpointOnly above. Name
  // each newly demoted source place once alongside the fast clock loop.
  if (explainRuntimeBodies && evalScheduler && useAOT &&
      !periodicClocks.empty()) {
    SymbolTable designSymbols(metadataDesign);
    auto findColdOp = [&](sim::SimFuncOp root) -> Operation * {
      SmallVector<sim::SimFuncOp> worklist{root};
      DenseSet<Operation *> seen;
      Operation *found = nullptr;
      while (!worklist.empty() && !found) {
        sim::SimFuncOp fn = worklist.pop_back_val();
        if (!fn || !seen.insert(fn.getOperation()).second)
          continue;
        fn.walk([&](Operation *op) {
          if (sim::isColdRuntimeCheckpoint(op) &&
              !analysis::isDirectOutput(op)) {
            found = op;
            return WalkResult::interrupt();
          }
          if (auto call = dyn_cast<sim::SimCallOp>(op))
            if (auto callee =
                    designSymbols.lookup<sim::SimFuncOp>(call.getCallee()))
              worklist.push_back(callee);
          return WalkResult::advance();
        });
      }
      return found;
    };
    for (sim::SimFuncOp actor :
         metadataDesign.getBody().front().getOps<sim::SimFuncOp>()) {
      if (preCheckpointOnlyActors.contains(actor) ||
          aotEligibility.getRuntimeCheckpointActors().contains(actor))
        continue;
      auto bodyRef =
          ::talos::schedule::get<::talos::schedule::Field::EvalBody>(actor);
      auto body = bodyRef
                      ? designSymbols.lookup<sim::SimFuncOp>(bodyRef.getValue())
                      : sim::SimFuncOp{};
      if (!body ||
          !::talos::schedule::has<::talos::schedule::Field::EvalCheckpointOnly>(
              body))
        continue;
      Operation *cause = findColdOp(body);
      Location place = cause ? cause->getLoc() : actor.getLoc();
      if (recordExplainedRuntimeBodyPlace(place))
        sim::reportProcessFallback(module, "runtime-body", "runtime-operation",
                                   actor, place, {});
    }
  }

  return success();
}

} // namespace talos::detail

namespace talos {
#define GEN_PASS_DEF_SPECIALIZENATIVECAPTURESPASS
#define GEN_PASS_DEF_MARKCLEANNATIVENBAPASS
#define GEN_PASS_DEF_SPECIALIZENATIVEEVALPASS
#define GEN_PASS_DEF_ANNOTATECOMPACTNATIVENBAPASS
#include "talos/Dialect/Schedule/Transforms/Passes.h.inc"
namespace {
class SpecializeNativeCapturesPass final
    : public impl::SpecializeNativeCapturesPassBase<
          SpecializeNativeCapturesPass> {
  void runOnOperation() override {
    using Analysis = detail::NativePipelineAnalysis;
    auto cached = getCachedAnalysis<Analysis>();
    if (!cached) {
      getOperation().emitError("schedule-specialize-native-captures requires "
                               "the native preparation pipeline analysis");
      return signalPassFailure();
    }
    auto &state = cached->get();
    if (state.stage != Analysis::Stage::Actors) {
      getOperation().emitError("schedule-specialize-native-captures requires "
                               "native pipeline phase Actors");
      return signalPassFailure();
    }
    if (failed(state.specializeCaptures()))
      return signalPassFailure();
    state.stage = Analysis::Stage::Captures;
    markAnalysesPreserved<Analysis>();
  }
};
class MarkCleanNativeNBAPass final
    : public impl::MarkCleanNativeNBAPassBase<MarkCleanNativeNBAPass> {
  void runOnOperation() override {
    using Analysis = detail::NativePipelineAnalysis;
    auto cached = getCachedAnalysis<Analysis>();
    if (!cached) {
      getOperation().emitError("schedule-mark-clean-native-nba requires the "
                               "native preparation pipeline analysis");
      return signalPassFailure();
    }
    auto &state = cached->get();
    if (state.stage != Analysis::Stage::Roots) {
      getOperation().emitError("schedule-mark-clean-native-nba requires native "
                               "pipeline phase Roots");
      return signalPassFailure();
    }
    if (failed(state.markCleanNBA()))
      return signalPassFailure();
    state.stage = Analysis::Stage::CleanNBA;
    markAnalysesPreserved<Analysis>();
  }
};
class SpecializeNativeEvalPass final
    : public impl::SpecializeNativeEvalPassBase<SpecializeNativeEvalPass> {
  void runOnOperation() override {
    using Analysis = detail::NativePipelineAnalysis;
    auto cached = getCachedAnalysis<Analysis>();
    if (!cached) {
      getOperation().emitError("schedule-specialize-native-eval requires the "
                               "native preparation pipeline analysis");
      return signalPassFailure();
    }
    auto &state = cached->get();
    if (state.stage != Analysis::Stage::CleanNBA) {
      getOperation().emitError("schedule-specialize-native-eval requires "
                               "native pipeline phase CleanNBA");
      return signalPassFailure();
    }
    if (failed(state.specializeEval()))
      return signalPassFailure();
    state.stage = Analysis::Stage::EvalVariants;
    markAnalysesPreserved<Analysis>();
  }
};
class AnnotateCompactNativeNBAPass final
    : public impl::AnnotateCompactNativeNBAPassBase<
          AnnotateCompactNativeNBAPass> {
  void runOnOperation() override {
    detail::annotateCompactNBAMetadata(getOperation());
    // Only operation-local certificates change; frame and owner identities do
    // not.
    markAnalysesPreserved<detail::NativePipelineAnalysis>();
  }
};
} // namespace
} // namespace talos
