//===- NativePartitionCost.h - Definition-local partition weights -*- C++
//-*-===//

#ifndef TALOS_TOOLS_DRIVER_NATIVEPARTITIONCOST_H
#define TALOS_TOOLS_DRIVER_NATIVEPARTITIONCOST_H

#include "talos/LLVM/FunctionRoles.h"

#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/Instruction.h"

#include <algorithm>
#include <cstdint>

namespace talos::driver::detail {

inline uint64_t estimateNativeGlobalWeight(const llvm::GlobalVariable &global) {
  if (!global.hasInitializer())
    return 1;
  uint64_t weight = 1;
  llvm::SmallVector<const llvm::Constant *> worklist{global.getInitializer()};
  llvm::SmallPtrSet<const llvm::Constant *, 32> visited;
  while (!worklist.empty()) {
    const llvm::Constant *constant = worklist.pop_back_val();
    if (!visited.insert(constant).second)
      continue;
    // Referenced definitions receive their own SplitUnit. Charge the address
    // here, not the referenced initializer graph: following GlobalValue
    // operands both double-counts shared state and repeatedly walks cycles in
    // reflection/dispatch tables for every incoming reference.
    if (llvm::isa<llvm::GlobalValue>(constant)) {
      ++weight;
      continue;
    }
    if (auto *data = llvm::dyn_cast<llvm::ConstantDataSequential>(constant))
      weight += std::max<uint64_t>(1, (data->getNumElements() + 31) / 32);
    else
      weight += std::max<unsigned>(1, constant->getNumOperands());
    for (const llvm::Use &operand : constant->operands())
      if (auto *child = llvm::dyn_cast<llvm::Constant>(operand.get()))
        worklist.push_back(child);
  }
  return weight;
}

/// Whether `value` is a function with the role kHandOverFnAttr or local data
/// that only such functions name. The other definitions are placed as if these
/// did not exist, so that a rare path does not change what is inlined into the
/// evaluator.
inline bool isHandOverDefinition(const llvm::GlobalValue &value) {
  if (auto *function = llvm::dyn_cast<llvm::Function>(&value))
    return function->hasFnAttribute(kHandOverFnAttr);
  if (!value.hasLocalLinkage() || value.use_empty())
    return false;
  llvm::SmallVector<const llvm::User *> worklist(value.user_begin(),
                                                 value.user_end());
  llvm::SmallPtrSet<const llvm::User *, 8> visited;
  while (!worklist.empty()) {
    const llvm::User *user = worklist.pop_back_val();
    if (!visited.insert(user).second)
      continue;
    if (auto *instruction = llvm::dyn_cast<llvm::Instruction>(user)) {
      if (!instruction->getFunction()->hasFnAttribute(kHandOverFnAttr))
        return false;
      continue;
    }
    if (llvm::isa<llvm::GlobalValue>(user))
      return false;
    worklist.append(user->user_begin(), user->user_end());
  }
  return true;
}

} // namespace talos::driver::detail

#endif
