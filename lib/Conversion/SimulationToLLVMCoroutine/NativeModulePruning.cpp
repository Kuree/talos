//===- NativeModulePruning.cpp - Closed-world MLIR symbol pruning --------===//

#include "talos/Analysis/ParallelWalk.h"
#include "talos/Conversion/Passes.h"
#include "talos/Conversion/SimulationToLLVMCoroutine.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Native/NativeDialect.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Verifier.h"
#include "mlir/Pass/PassManager.h"
#include "mlir/Transforms/Passes.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_PRUNENATIVEEXECUTABLESYMBOLSPASS
#include "talos/Conversion/Passes.h.inc"

namespace {

/// SymbolDCE (mlir/lib/Transforms/SymbolDCE.cpp) for a module without nested
/// symbol tables. Each top-level operation's symbol uses are gathered
/// concurrently; liveness then propagates from the same roots, and dead
/// symbols are erased in module order. Returns false without changing
/// anything when SymbolDCE itself must run: for nested symbol tables, or for a
/// live operation whose uses cannot be enumerated, which it reports.
bool eraseDeadModuleSymbols(ModuleOp module) {
  if (analysis::anyNested<Operation *>(module, [&](Operation *operation) {
        return operation != module.getOperation() &&
               operation->hasTrait<OpTrait::SymbolTable>();
      }))
    return false;
  SmallVector<Operation *> operations;
  for (Operation &operation : *module.getBody())
    operations.push_back(&operation);
  // Without nested symbol tables only flat references can resolve.
  SmallVector<SmallVector<StringAttr, 2>> uses(operations.size());
  SmallVector<char> unknown(operations.size(), false);
  analysis::parallelForChunked(
      module.getContext(), operations.size(), [&](size_t index) {
        auto found = SymbolTable::getSymbolUses(operations[index]);
        if (!found) {
          unknown[index] = true;
          return;
        }
        for (const auto &use : *found)
          if (use.getSymbolRef().getNestedReferences().empty())
            uses[index].push_back(use.getSymbolRef().getRootReference());
      });
  // Resolve like mlir::SymbolTable: the first operation with a name.
  DenseMap<StringAttr, unsigned> symbols;
  for (auto [index, operation] : llvm::enumerate(operations))
    if (auto name = operation->getAttrOfType<StringAttr>(
            SymbolTable::getSymbolAttrName()))
      symbols.try_emplace(name, index);
  bool hidden = true;
  if (auto self = dyn_cast<SymbolOpInterface>(module.getOperation());
      self && module->getParentOp())
    hidden = self.isPrivate();
  SmallVector<char> live(operations.size(), false);
  SmallVector<unsigned> worklist;
  for (auto [index, operation] : llvm::enumerate(operations)) {
    auto symbol = dyn_cast<SymbolOpInterface>(operation);
    if (!symbol) {
      worklist.push_back(index);
      continue;
    }
    bool discardable =
        (hidden || symbol.isPrivate()) && symbol.canDiscardOnUseEmpty();
    if (!discardable && !live[index]) {
      live[index] = true;
      worklist.push_back(index);
    }
  }
  while (!worklist.empty()) {
    unsigned index = worklist.pop_back_val();
    if (unknown[index])
      return false;
    for (StringAttr name : uses[index]) {
      auto found = symbols.find(name);
      if (found == symbols.end() || live[found->second])
        continue;
      live[found->second] = true;
      worklist.push_back(found->second);
    }
  }
  for (auto [index, operation] : llvm::enumerate(operations))
    if (isa<SymbolOpInterface>(operation) && !live[index])
      operation->erase();
  return true;
}

class PruneNativeExecutableSymbolsPass final
    : public impl::PruneNativeExecutableSymbolsPassBase<
          PruneNativeExecutableSymbolsPass> {
public:
  using Base::Base;

  void runOnOperation() override {
    ModuleOp module = getOperation();
    llvm::StringSet<> keepExports;
    for (const std::string &name : exports)
      keepExports.insert(name);
    for (LLVM::LLVMFuncOp function : module.getOps<LLVM::LLVMFuncOp>())
      if (dpi::has<dpi::Export>(function))
        keepExports.insert(function.getSymName());
    // The manifest is an ownership inventory, not a set of live entry points.
    native::remove<native::PhysicalPartitionManifest>(module);
    FailureOr<llvm::StringSet<>> removed =
        pruneNativeExecutableSymbols(module, keepExports, /*verifyEach=*/false);
    if (failed(removed))
      return signalPassFailure();
    if (native::has<native::DebugTiming>(module)) {
      llvm::errs() << "talos native pruning: MLIR symbols removed="
                   << removed->size() << '\n';
      reportNativePrunedSymbols(*removed, "MLIR");
    }
  }
};

} // namespace

StringRef nativePrunedSymbolCategory(StringRef name) {
  if (name.ends_with(".__talos_bytecode_entry"))
    return "bytecode-entry";
  if (name.starts_with("__talos_eval_variant_dispatch_"))
    return "variant-dispatch";
  if (name.contains(".__talos_frame_"))
    return "frame";
  if (name.contains(".__talos_process_descriptor"))
    return "process-descriptor";
  if (name.contains(".__talos_spawn") || name.contains(".__talos_schedule_") ||
      name.contains(".__talos_bytecode_continuations"))
    return "spawn";
  if (name.contains(".__talos_activate"))
    return "activation";
  if (name.contains(".__talos_coro_"))
    return "coroutine";
  if (name.contains(".__talos_eval_") || name.contains(".__talos_clean"))
    return "eval";
  if (name.contains(".__talos_native_execute") ||
      name.contains(".__talos_execute"))
    return "execute";
  return "other";
}

void reportNativePrunedSymbols(const llvm::StringSet<> &removed,
                               StringRef stage) {
  SmallVector<StringRef> names;
  llvm::SmallMapVector<StringRef, size_t, 8> counts;
  names.reserve(removed.size());
  for (const auto &entry : removed)
    names.push_back(entry.getKey());
  llvm::sort(names);
  for (StringRef name : names) {
    StringRef category = nativePrunedSymbolCategory(name);
    ++counts[category];
    llvm::errs() << "talos native pruned symbol: stage=" << stage
                 << " category=" << category << " name=" << name << '\n';
  }
  for (const auto &[category, count] : counts)
    llvm::errs() << "talos native pruning category: stage=" << stage
                 << " category=" << category << " symbols=" << count << '\n';
}

FailureOr<llvm::StringSet<>>
pruneNativeExecutableSymbols(ModuleOp module, const llvm::StringSet<> &exports,
                             bool verifyEach) {
  llvm::StringSet<> candidates;
  for (Operation &operation : module.getBody()->getOperations()) {
    auto symbol = dyn_cast<SymbolOpInterface>(&operation);
    if (!symbol)
      continue;
    StringRef name = symbol.getName();
    if (name == "main" || exports.contains(name) || name.starts_with("llvm."))
      continue;
    if (auto function = dyn_cast<LLVM::LLVMFuncOp>(&operation)) {
      if (function.isExternal())
        continue;
    } else if (!isa<LLVM::GlobalOp>(&operation)) {
      continue;
    }
    candidates.insert(name);
    symbol.setPrivate();
  }
  if (eraseDeadModuleSymbols(module)) {
    if (verifyEach && failed(verify(module)))
      return failure();
  } else {
    PassManager passes(module.getContext());
    passes.enableVerifier(verifyEach);
    passes.addPass(createSymbolDCEPass());
    if (failed(passes.run(module)))
      return failure();
  }
  for (Operation &operation : module.getBody()->getOperations())
    if (auto symbol = dyn_cast<SymbolOpInterface>(&operation))
      candidates.erase(symbol.getName());
  return candidates;
}

} // namespace talos
