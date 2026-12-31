//===- SimulationNBAPlanMaterialization.cpp - Materialize static NBA plans -------===//

#include "SimulationNBALowering.h"
#include "SimulationToLLVMCoroutinePrivate.h"

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Conversion/SimulationRuntime.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Runtime/StableHandle.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/LoopLikeInterface.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/Twine.h"

#include <limits>

using namespace mlir;

namespace talos::detail {
Value addQueuedRoot(OpBuilder &builder, Location location, uint32_t root,
                    Value pending) {
  Type i64 = builder.getI64Type();
  Value words = LLVM::AddressOfOp::create(
      builder, location, LLVM::LLVMPointerType::get(builder.getContext()),
      nbaQueuedRootsName);
  Value address = byteGEP(builder, location, words, uint64_t{root / 64} * 8);
  Value word = LLVM::LoadOp::create(builder, location, i64, address, 8);
  Value mask = llvmConstant(builder, location, i64, uint64_t{1} << (root % 64));
  Value queued = arith::AndIOp::create(builder, location, word, mask);
  return arith::OrIOp::create(builder, location, pending, queued);
}

LogicalResult
materializeGeneratedNBAAccumulators(ModuleOp module,
                                    const NativeStaticNBAPlan &plan) {
  if (plan.generatedAccumulators.size() != plan.roots.size() ||
      plan.generatedOffsets.size() != plan.roots.size() ||
      plan.generatedCommitRegions.size() != plan.roots.size() ||
      plan.generatedCompactStages.size() != plan.roots.size() ||
      plan.generatedFullRootStages.size() != plan.roots.size() ||
      plan.generatedFixedWriteMasks.size() != plan.roots.size())
    return module.emitError("generated NBA accumulator plan is malformed");
  OpBuilder builder(module.getContext());
  Location location = module.getLoc();
  // A two-state executable's records have no X/Z field (the runtime's
  // TwoStateNBAAccumulator).
  Type storageType = LLVM::LLVMArrayType::get(
      builder.getI8Type(),
      getNBAAccumulatorRecordBytes(native::has<native::TwoState>(module)));
  // Packed NBA staging references these arrays before coordinator emission.
  // Their sizes are already fixed by the native NBA plan.
  uint64_t words = (plan.roots.size() + 63) / 64;
  for (auto [name, count] :
       {std::pair<StringRef, uint64_t>{"__talos_aot_nba_dirty_roots_v1", words},
        {"__talos_aot_nba_dirty_summary_v1", (words + 63) / 64}}) {
    if (!count)
      continue;
    builder.setInsertionPointToStart(module.getBody());
    LLVM::GlobalOp::create(
        builder, location,
        LLVM::LLVMArrayType::get(builder.getI64Type(), count), false,
        LLVM::Linkage::External, name, Attribute{}, 8);
  }
  if (words && (plan.generatedBesideOrderedQueue ||
                llvm::is_contained(plan.unchangedSafeRoots, true) ||
                !plan.unchangedSiteWidths.empty())) {
    Type type = LLVM::LLVMArrayType::get(builder.getI64Type(), words);
    builder.setInsertionPointToStart(module.getBody());
    auto global = LLVM::GlobalOp::create(builder, location, type, false,
                                         LLVM::Linkage::Internal,
                                         nbaQueuedRootsName, Attribute{}, 8);
    Block *initializer = new Block;
    global.getInitializerRegion().push_back(initializer);
    builder.setInsertionPointToStart(initializer);
    LLVM::ReturnOp::create(builder, location,
                           LLVM::ZeroOp::create(builder, location, type));
  }
  if (native::has<native::CheckWakeups>(module))
    declareNativeRuntime(module, NativeRuntimeEntry::ContextNoteNbaLeftOut);
  // A two-state eval copy that stages an unknown NBA payload records it in
  // the step evidence when packed staging lowers (IEEE 1800-2023 10.4.2).
  if (llvm::any_of(plan.generatedAccumulators,
                   [](const std::string &name) { return !name.empty(); }))
    materializeEvalStepFourStateGlobals(module, words);
  llvm::StringSet<> globals;
  for (auto global : module.getOps<LLVM::GlobalOp>())
    globals.insert(global.getSymName());
  for (StringRef name : plan.generatedAccumulators) {
    if (name.empty())
      continue;
    if (!globals.insert(name).second)
      return module.emitError("generated NBA accumulator symbol is duplicated");
    builder.setInsertionPointToStart(module.getBody());
    // The hot scalar value/unknown pair occupies the first 64 bytes. Keep
    // it on one cache line independent of neighboring globals' sizes.
    auto global =
        LLVM::GlobalOp::create(builder, location, storageType, false,
                               LLVM::Linkage::Internal, name, Attribute{}, 64);
    Block *initializer = new Block;
    global.getInitializerRegion().push_back(initializer);
    builder.setInsertionPointToStart(initializer);
    LLVM::ReturnOp::create(
        builder, location,
        LLVM::ZeroOp::create(builder, location, storageType));
  }
  return success();
}

void materializeEvalStepFourStateGlobals(ModuleOp module, uint64_t taintWords) {
  OpBuilder builder(module.getContext());
  Location location = module.getLoc();
  builder.setInsertionPointToStart(module.getBody());
  if (!module.lookupSymbol(evalStepFourStateFallbackName))
    LLVM::GlobalOp::create(
        builder, location, builder.getI8Type(), false, LLVM::Linkage::Internal,
        evalStepFourStateFallbackName, builder.getI8IntegerAttr(0), 1);
  StringRef taintName = schedule::getEvalMaskGlobalName(
      schedule::EvalMask::StepFourStateNBARoots);
  if (taintWords == 0 || module.lookupSymbol(taintName))
    return;
  Type taintType = LLVM::LLVMArrayType::get(builder.getI64Type(), taintWords);
  auto taint = LLVM::GlobalOp::create(builder, location, taintType, false,
                                      LLVM::Linkage::Internal, taintName,
                                      Attribute{}, 8);
  Block *initializer = new Block;
  taint.getInitializerRegion().push_back(initializer);
  builder.setInsertionPointToStart(initializer);
  LLVM::ReturnOp::create(builder, location,
                         LLVM::ZeroOp::create(builder, location, taintType));
}

} // namespace talos::detail
