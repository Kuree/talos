//===- PassPlugin.cpp - opt plugin entry for the Talos LLVM passes -------===//
//
//===----------------------------------------------------------------------===//

#include "talos/LLVM/ClockedGuardLayout.h"

#include "llvm/Config/llvm-config.h"
#include "llvm/Plugins/PassPlugin.h"

extern "C" LLVM_ATTRIBUTE_WEAK llvm::PassPluginLibraryInfo
llvmGetPassPluginInfo() {
  return {LLVM_PLUGIN_API_VERSION, "TalosLLVMPasses", LLVM_VERSION_STRING,
          talos::registerTalosLLVMPasses};
}
