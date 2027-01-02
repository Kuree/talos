//===- NativeModulePruning.h - LLVM model reachability ----------*- C++ -*-===//

#ifndef TALOS_TOOLS_DRIVER_NATIVEMODULEPRUNING_H
#define TALOS_TOOLS_DRIVER_NATIVEMODULEPRUNING_H

#include "llvm/ADT/StringSet.h"
#include "llvm/IR/Module.h"
#include "llvm/Transforms/IPO/GlobalDCE.h"
#include "llvm/Transforms/IPO/Internalize.h"

namespace talos::driver::detail {

/// Only for a complete generated executable model, before linking foreign
/// inputs. Its external entry points are main and the explicitly inventoried
/// DPI exports; runtime callbacks remain reachable through address constants.
/// Object/IR emission must retain its open-world linkage contract.
inline llvm::StringSet<>
pruneNativeExecutableModel(llvm::Module &module,
                           const llvm::StringSet<> &exports) {
  llvm::StringSet<> definitions;
  for (const llvm::GlobalValue &value : module.global_values())
    if (!value.isDeclaration())
      definitions.insert(value.getName());
  llvm::internalizeModule(module, [&](const llvm::GlobalValue &value) {
    return value.getName() == "main" || exports.contains(value.getName());
  });
  llvm::ModuleAnalysisManager analyses;
  llvm::GlobalDCEPass().run(module, analyses);
  for (const llvm::GlobalValue &value : module.global_values())
    definitions.erase(value.getName());
  return definitions;
}

} // namespace talos::driver::detail

#endif
