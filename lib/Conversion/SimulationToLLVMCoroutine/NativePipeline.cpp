#include "NativeRankPlanning.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Pass/PassManager.h"
#include "talos/Analysis/NativeEvalRankAnalysis.h"
#include "talos/Conversion/Passes.h"
#include "talos/Conversion/SimulationToLLVMCoroutine.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
namespace talos {
using analysis::NativeRankStrategy;
void detail::buildNativeProcesses(mlir::OpPassManager &manager,
                                  bool nativeWords, bool nativeAggregates,
                                  NativeRankTrial *trial) {
  // Bytecode and the actor CFG stay canonical. Lower address selections only
  // in their borrowed invocation bodies, before native storage admission.
  manager.addPass(createPrepareSynchronousNativeTasksPass());
  SpecializeReferenceJoinsPassOptions joins;
  joins.nativeBodiesOnly = true;
  manager.nest<sim::SimDesignOp>().nest<sim::SimFuncOp>().addPass(
      createSpecializeReferenceJoinsPass(joins));
  manager.nest<sim::SimFuncOp>().addPass(
      createSpecializeReferenceJoinsPass(joins));
  LowerConditionalReferenceAccessesPassOptions reads;
  reads.nativeBodiesOnly = true;
  manager.nest<sim::SimDesignOp>().nest<sim::SimFuncOp>().addPass(
      createLowerConditionalReferenceAccessesPass(reads));
  manager.nest<sim::SimFuncOp>().addPass(
      createLowerConditionalReferenceAccessesPass(reads));
  manager.addPass(createPrepareNativeScheduleInputsPass());
  manager.addPass(createPlanNativeStatePass());
  manager.addPass(createPrepareNativeProcessFramesPass());
  manager.addPass(createPlanNativeTransfersPass());
  manager.addPass(createShareNativeTransfersPass());
  manager.addPass(createPlanNativeActorsPass());
  manager.addPass(createSpecializeNativeCapturesPass());
  manager.addPass(createPlanNativeSchedulePass());
  manager.addPass(createPrepareNativeManagedRootsPass());
  manager.addPass(createMarkCleanNativeNBAPass());
  manager.addPass(createSpecializeNativeEvalPass());
  if (nativeAggregates)
    manager.addPass(createPrepareNativeAggregatesPass());
  if (nativeWords)
    manager.addPass(createOptimizeNativeWordsPass());
  manager.addPass(createLowerNativeWordRegionsPass());
  // Two-state copies consume the final eval bodies and their native word
  // regions; bytecode stays canonical. Whole activations are versioned first;
  // region versioning leaves those activations alone.
  manager.addPass(createVersionKnownActivationsPass());
  manager.addPass(createVersionKnownRegionsPass());
  // Each version forwards its own values: reads of state an activation
  // already wrote or read take that SSA value; the writes stay.
  manager.addPass(createTalosSimForwardActivationStatePass());
  manager.addPass(createPrepareNativeTransferKernelsPass());
  manager.addPass(createAnnotateCompactNativeNBAPass());
  manager.addPass(createPrepareNativeFragmentsPass());
  manager.addPass(createPlanNativeEvalOwnershipPass());
  manager.addPass(createAnnotateCompactNativeNBAPass());
  manager.addPass(createPlanNativeExecutableNodesPass());
  manager.addPass(trial ? createTrialResolveNativeEvalSchedulePass(*trial)
                        : createResolveNativeEvalSchedulePass());
  manager.addPass(createAdmitNativeStartedOwnersPass());
  manager.addPass(createMaterializeNativeProcessesPass());
}

void buildSimulationToLLVMCoroutinePipeline(
    mlir::OpPassManager &manager, bool nativeWords, bool nativeAggregates,
    analysis::NativeRankStrategy strategy) {
  if (strategy == NativeRankStrategy::Heuristic)
    detail::buildNativeProcesses(manager, nativeWords, nativeAggregates);
  else {
    RankNativeProcessesPassOptions rankOptions;
    rankOptions.strategy = strategy;
    rankOptions.nativeWords = nativeWords;
    rankOptions.nativeAggregates = nativeAggregates;
    manager.addPass(createRankNativeProcessesPass(rankOptions));
  }

  manager.addPass(createThinNativeGCCollectionsPass());
  manager.addPass(createLowerNativeGCCollectionsPass());
  // Clean packed lowering's output where it was produced, one function at a
  // time, so conversion and the module-wide finalization see the reduced IR.
  manager.nest<mlir::func::FuncOp>().addPass(createCleanupNativeFunctionPass());
  manager.addPass(createPrepareNativeLLVMFunctionsPass());
  manager.nest<mlir::LLVM::LLVMFuncOp>().addPass(
      createConvertNativeFunctionBodyPass());
  buildNativeLLVMFinalizationPipeline(manager);
}
void buildNativeLLVMFinalizationPipeline(mlir::OpPassManager &manager) {
  manager.addPass(createFinalizeNativeLLVMWrappersPass());
  // Producers emit state-plane accesses as typed operations; the last stage
  // lowers them to LLVM memory accesses.
  manager.addPass(createMaterializeNativeEvalRoutesPass());
  manager.addPass(createPublishNativeProofsPass());
  manager.addPass(createMaterializeNativeEvalGroupBodiesPass());
  // Group materialization is the last pass that reads ready set and eval
  // mask words as typed accesses; later passes see the LLVM accesses they
  // stand for.
  mlir::OpPassManager &words = manager.nest<mlir::LLVM::LLVMFuncOp>();
  words.addPass(createLowerNativeReadyWordsPass());
  words.addPass(createLowerNativeMaskWordsPass());
  manager.addPass(createMaterializeNativeEvalTransactionsPass());
  manager.nest<mlir::LLVM::LLVMFuncOp>().addPass(createReuseNativeGCLanePass());
  manager.addPass(createFinalizeNativeFunctionsPass());
}
void registerSimulationToLLVMCoroutinePipeline() {
  struct Options : mlir::PassPipelineOptions<Options> {
    Option<NativeRankStrategy> strategy{
        *this, "native-rank", llvm::cl::desc("Native evaluator rank analysis"),
        detail::nativeRankStrategyValues(),
        llvm::cl::init(NativeRankStrategy::Heuristic)};
    Option<bool> nativeWords{
        *this, "native-words",
        llvm::cl::desc("Optimize independent native word lanes"),
        llvm::cl::init(true)};
    Option<bool> nativeAggregates{
        *this, "native-aggregates",
        llvm::cl::desc("Forward proved native SSA array elements"),
        llvm::cl::init(true)};
  };
  mlir::PassPipelineRegistration<Options>(
      "convert-talos-sim-processes-to-llvm-coroutines",
      "Plan, specialize, and lower native simulation processes",
      [](mlir::OpPassManager &manager, const Options &options) {
        buildSimulationToLLVMCoroutinePipeline(manager, options.nativeWords,
                                               options.nativeAggregates,
                                               options.strategy);
      });
}
} // namespace talos
