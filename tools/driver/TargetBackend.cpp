//===- TargetBackend.cpp - Target-independent code generation ------------===//
//
// The pipeline every target shares: MLIR lowering, LLVM translation, the VPI
// and state-synchronization lifecycle, optimization, and writing an object or
// bitcode. Only target initialization, the target machine and the link differ,
// and those are dispatched through TargetBackend.
//
//===----------------------------------------------------------------------===//

#include "TargetBackend.h"
#include "talos/Conversion/SimulationToSchedule.h"
#include "talos/Dialect/Native/EmbeddedDesignValidator.h"
#include "talos/Dialect/Native/FallbackReport.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Native/NativeRuntimeEntries.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"
#include "talos/Runtime/Runtime.h"

#include "BackendUtils.h"
#include "NativeBackend.h"
#include "NativeExecutionCounts.h"
#include "NativeGlobalInitializers.h"
#include "NativeModulePruning.h"
#include "NativePartitionCost.h"
#include "NativeSplitClusters.h"
#include "PassFailure.h"
#include "PassIRDump.h"
#include "WasmBackend.h"

#include "talos/Analysis/NativeAOTAnalysis.h"
#include "talos/Conversion/Passes.h"
#include "talos/Conversion/RuntimeToLLVM.h"
#include "talos/Conversion/SimulationToBytecode.h"
#include "talos/Conversion/SimulationToLLVMCoroutine.h"
#include "talos/Dialect/Runtime/RuntimeDialect.h"
#include "talos/Dialect/SAIF/SAIFDialect.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"
#include "talos/LLVM/ClockedGuardLayout.h"
#include "talos/LLVM/ClockedKernelOutlining.h"
#include "talos/LLVM/FunctionRoles.h"
#include "talos/LLVM/WideIntegerVectorization.h"
#include "talos/Runtime/OutputItemFlags.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/DialectRegistry.h"
#include "mlir/Pass/PassManager.h"
#include "mlir/Target/LLVMIR/Dialect/Builtin/BuiltinToLLVMIRTranslation.h"
#include "mlir/Target/LLVMIR/Dialect/LLVMIR/LLVMToLLVMIRTranslation.h"
#include "mlir/Target/LLVMIR/Export.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Analysis/ModuleSummaryAnalysis.h"
#include "llvm/Analysis/ProfileSummaryInfo.h"
#include "llvm/Bitcode/BitcodeReader.h"
#include "llvm/Bitcode/BitcodeWriter.h"
#include "llvm/CodeGen/MachineFunction.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/LegacyPassManager.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"
#include "llvm/PassInfo.h"
#include "llvm/PassRegistry.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/ThreadPool.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Support/xxhash.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/Transforms/Coroutines/CoroCleanup.h"
#include "llvm/Transforms/Coroutines/CoroEarly.h"
#include "llvm/Transforms/Coroutines/CoroSplit.h"
#include "llvm/Transforms/Utils/AssignGUID.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/ValueMapper.h"

#include <chrono>
#include <memory>
#include <mutex>
#include <numeric>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include <optional>
#include <system_error>

using namespace llvm;
using namespace mlir;

namespace talos::driver {

CodeGenOptLevel getCodeGenOptLevel(uint32_t level) {
  switch (level) {
  case 0:
    return CodeGenOptLevel::None;
  case 1:
    return CodeGenOptLevel::Less;
  case 2:
    return CodeGenOptLevel::Default;
  default:
    return CodeGenOptLevel::Aggressive;
  }
}

FailureOr<SmallString<256>> makeTemporaryBeside(StringRef output,
                                                StringRef suffix) {
  SmallString<256> pattern(output);
  pattern.append(".tmp-%%%%%%");
  pattern.append(suffix);
  int descriptor = -1;
  SmallString<256> path;
  if (sys::fs::createUniqueFile(pattern, descriptor, path))
    return failure();
  sys::Process::SafelyCloseFileDescriptor(descriptor);
  return path;
}

LogicalResult atomicallyReplace(StringRef temporary, StringRef output) {
  std::error_code error = sys::fs::rename(temporary, output);
  if (error) {
    errs() << "talos: error: could not publish '" << output
           << "': " << error.message() << '\n';
    return failure();
  }
  return success();
}

FailureOr<std::string> getSharedLibraryRunpath(StringRef outputPath,
                                               StringRef suppliedDirectory,
                                               bool suppliedPathWasAbsolute,
                                               StringRef origin) {
  SmallString<256> directory(suppliedDirectory);
  if (suppliedPathWasAbsolute) {
    sys::path::remove_dots(directory, true);
    return directory.str().str();
  }
  SmallString<256> image(outputPath);
  if (std::error_code error = sys::fs::make_absolute(image)) {
    errs() << "talos: error: could not resolve output directory for "
              "runpath generation: "
           << error.message() << '\n';
    return failure();
  }
  sys::path::remove_dots(image, true);
  sys::path::remove_filename(image);
  if (std::error_code error = sys::fs::make_absolute(directory)) {
    errs() << "talos: error: could not resolve shared-library directory '"
           << suppliedDirectory << "': " << error.message() << '\n';
    return failure();
  }
  sys::path::remove_dots(directory, true);
  // Both paths are absolute and normalized: drop their common prefix, then
  // climb out of the rest of the image directory.
  auto from = sys::path::begin(image), fromEnd = sys::path::end(image);
  auto to = sys::path::begin(directory), toEnd = sys::path::end(directory);
  for (; from != fromEnd && to != toEnd && *from == *to; ++from, ++to) {
  }
  std::string runpath = origin.str();
  for (; from != fromEnd; ++from)
    runpath += "/..";
  for (; to != toEnd; ++to)
    runpath += ("/" + *to).str();
  return runpath;
}

ArrayRef<StringLiteral> getRuntimeDPIEntryPoints() {
  static constexpr StringLiteral names[] = {
      "svDpiVersion",       "svGetBitselBit",    "svGetBitselLogic",
      "svPutBitselBit",     "svPutBitselLogic",  "svGetPartselBit",
      "svGetPartselLogic",  "svPutPartselBit",   "svPutPartselLogic",
      "svGetScope",         "svSetScope",        "svGetNameFromScope",
      "svGetScopeFromName", "svPutUserData",     "svGetUserData",
      "svGetCallerInfo",    "svIsDisabledState", "svAckDisabledState",
      "svGetTime",          "svGetTimeUnit",     "svGetTimePrecision"};
  return names;
}

ArrayRef<StringLiteral> getRuntimeVPIEntryPoints() {
  static constexpr StringLiteral names[] = {
      "vpi_chk_error", "vpi_compare_objects", "vpi_control", "vpi_flush",
      "vpi_free_object", "vpi_get", "vpi_get64", "vpi_get_cb_info",
      "vpi_get_data", "vpi_get_delays", "vpi_get_str", "vpi_get_systf_info",
      "vpi_get_time", "vpi_get_userdata", "vpi_get_value",
      "vpi_get_value_array", "vpi_get_vlog_info", "vpi_handle",
      "vpi_handle_by_index", "vpi_handle_by_multi_index", "vpi_handle_by_name",
      "vpi_handle_multi", "vpi_iterate", "vpi_mcd_close", "vpi_mcd_flush",
      "vpi_mcd_name", "vpi_mcd_open", "vpi_mcd_printf", "vpi_mcd_vprintf",
      "vpi_printf", "vpi_put_delays", "vpi_put_userdata", "vpi_put_value",
      "vpi_put_value_array", "vpi_register_cb", "vpi_register_systf",
      "vpi_release_handle", "vpi_remove_cb", "vpi_scan", "vpi_vprintf",
      // Legacy PLI simulation control.
      "tf_dofinish", "tf_dostop",
      // Talos's object-model query for VPI applications.
      "talos_rt_v1_vpi_object_model"};
  return names;
}

std::optional<std::string>
TargetBackend::findSupportTree(StringRef executablePath) const {
  SmallString<256> executable(executablePath);
  if (sys::fs::make_absolute(executable))
    return std::nullopt;
  sys::path::remove_filename(executable);
  SmallVector<SmallString<256>, 2> candidates;
  SmallString<256> installed(executable);
  sys::path::append(installed, "..", "lib", "talos", "targets");
  sys::path::append(installed, getTriple());
  candidates.push_back(installed);
  SmallString<256> buildTree(executable);
  sys::path::append(buildTree, "..", "..", "lib", "talos");
  sys::path::append(buildTree, "targets", getTriple());
  candidates.push_back(buildTree);
  for (SmallString<256> &candidate : candidates) {
    sys::path::remove_dots(candidate, true);
    if (sys::fs::exists(Twine(candidate) + "/.complete"))
      return candidate.str().str();
  }
  return std::nullopt;
}

std::unique_ptr<TargetBackend> createTargetBackend(TargetKind target) {
  switch (target) {
  case TargetKind::Native:
#if TALOS_HAS_NATIVE_BACKEND
    return createNativeBackend();
#else
    return nullptr;
#endif
  case TargetKind::Wasm:
#if TALOS_HAS_WASM_BACKEND
    return createWasmBackend();
#else
    return nullptr;
#endif
  }
  return nullptr;
}

#if TALOS_HAS_NATIVE_BACKEND
namespace {
/// Native executables statically link the same runtime implementation the
/// compiler uses to validate embedded databases.
struct RuntimeDesignValidator final : native::EmbeddedDesignValidator {
  using EmbeddedDesignValidator::EmbeddedDesignValidator;

  bool
  validate(const talos_rt_execution_descriptor_v1 &descriptor) const override {
    return talos_rt_v1_design_validate(&descriptor) == TALOS_RT_OK;
  }
};
} // namespace
#endif

void registerTargetBackendServices(DialectRegistry &registry) {
#if TALOS_HAS_NATIVE_BACKEND
  registry.addExtension(+[](MLIRContext *, native::NativeDialect *dialect) {
    dialect->addInterfaces<RuntimeDesignValidator>();
  });
#else
  (void)registry;
#endif
}

namespace {

// Return pages freed by a discarded IR representation to the system before
// the parallel backend phase. glibc keeps them in the freeing thread's arena,
// where partition workers, which allocate from their own arenas, cannot reuse
// them; the whole design's MLIR would otherwise stay resident at peak.
void releaseFreedHeapPages() {
#if defined(__GLIBC__)
  malloc_trim(0);
#endif
}

OptimizationLevel getLLVMOptLevel(uint32_t level) {
  switch (level) {
  case 0:
    return OptimizationLevel::O0;
  case 1:
    return OptimizationLevel::O1;
  case 2:
    return OptimizationLevel::O2;
  default:
    return OptimizationLevel::O3;
  }
}

struct NativePartition {
  std::string id;
  SmallVector<std::string> members;
  SmallVector<std::string> exports;
};

struct NativePartitionPlan {
  SmallVector<NativePartition> partitions;
};

FailureOr<std::optional<NativePartitionPlan>>
readNativePartitionPlan(ModuleOp module) {
  auto manifest = native::get<native::PhysicalPartitionManifest>(module);
  if (!manifest)
    return std::optional<NativePartitionPlan>{};
  NativePartitionPlan plan;
  for (mlir::Attribute entryAttr : manifest) {
    auto entry = dyn_cast<native::PartitionAttr>(entryAttr);
    if (!entry)
      return module.emitError("has malformed physical partition manifest"),
             failure();
    NativePartition &partition = plan.partitions.emplace_back();
    partition.id = entry.getId().str();
    for (mlir::Attribute memberAttr : entry.getMembers()) {
      auto member = dyn_cast<FlatSymbolRefAttr>(memberAttr);
      if (!member)
        return module.emitError("has malformed physical partition member"),
               failure();
      partition.members.push_back(member.getValue().str());
    }
    for (mlir::Attribute exportAttr : entry.getExports()) {
      auto exportSymbol = dyn_cast<FlatSymbolRefAttr>(exportAttr);
      if (!exportSymbol)
        return module.emitError("has malformed physical partition export"),
               failure();
      partition.exports.push_back(exportSymbol.getValue().str());
    }
  }
  if (plan.partitions.empty())
    return std::optional<NativePartitionPlan>{};
  return std::optional<NativePartitionPlan>(std::move(plan));
}

bool shouldSplitNativeModule(const llvm::Module &module,
                             const NativePartitionPlan &plan) {
  if (plan.partitions.size() < 2)
    return false;
  uint64_t functionCount = 0;
  uint64_t instructionCount = 0;
  for (const llvm::Function &function : module) {
    if (function.isDeclaration())
      continue;
    ++functionCount;
    instructionCount += function.getInstructionCount();
    if (functionCount >= 128 || instructionCount >= 100000)
      return true;
  }
  return false;
}

struct NativeModuleSplitPlan {
  llvm::DenseMap<const llvm::GlobalValue *, unsigned> assignments;
  SmallVector<unsigned> groups;
  llvm::DenseSet<unsigned> nativeObjectGroups;
  /// Estimated size of each group.
  llvm::DenseMap<unsigned, uint64_t> weights;
  /// Additional bodies for the optimizer, emitted only by their owners.
  llvm::DenseMap<unsigned, SmallVector<const llvm::Function *>> helperImports;
  /// The helpers whose imported bodies are private copies: no object defines
  /// them for the others.
  llvm::SmallPtrSet<const llvm::Function *, 16> replicated;
};

// Use the same budget as the native outlier's helper affinity. It bounds the
// IR copied per helper per object, independently of LLVM's inlining policy.
constexpr unsigned kSmallNativeHelperInstructions = 256;

// Whether a copy of `function` in another object would behave as the original:
// its stack, the memory it reaches through its arguments, the globals it names
// and the functions it calls are the same wherever the copy runs. The split
// gives every global that a copy names one identity.
bool isImportableNativeHelper(const llvm::Function &function) {
  if (function.hasFnAttribute(llvm::Attribute::NoInline) ||
      function.isPresplitCoroutine() || function.hasComdat() ||
      function.hasSection() || function.hasPersonalityFn() ||
      function.hasPrefixData() || function.hasPrologueData())
    return false;
  SmallVector<const llvm::Constant *, 8> work;
  llvm::SmallPtrSet<const llvm::Constant *, 16> seen;
  for (const llvm::BasicBlock &block : function) {
    if (block.hasAddressTaken())
      return false;
    for (const llvm::Instruction &instruction : block) {
      if (const auto *call = dyn_cast<llvm::CallBase>(&instruction)) {
        // The coroutine passes rewrite a function around these intrinsics.
        const llvm::Function *callee = call->getCalledFunction();
        if (call->isInlineAsm() ||
            (callee && callee->getName().starts_with("llvm.coro.")))
          return false;
      }
      for (const llvm::Value *operand : instruction.operands())
        if (const auto *constant = dyn_cast<llvm::Constant>(operand))
          if (seen.insert(constant).second)
            work.push_back(constant);
    }
  }
  while (!work.empty()) {
    const llvm::Constant *constant = work.pop_back_val();
    if (isa<llvm::GlobalValue>(constant))
      continue;
    if (isa<llvm::BlockAddress, llvm::DSOLocalEquivalent, llvm::NoCFIValue>(
            constant))
      return false;
    for (const llvm::Value *operand : constant->operands())
      if (const auto *nested = dyn_cast<llvm::Constant>(operand))
        if (seen.insert(nested).second)
          work.push_back(nested);
  }
  return true;
}

Expected<NativeModuleSplitPlan>
planNativeModuleSplit(llvm::Module &module, const NativePartitionPlan &plan,
                      bool keepPrivateReadDefinitions, bool optimizePartitions,
                      bool thinLTO) {
  // The semantic manifest supplies stable ownership and dependency identity,
  // but an owner can contain a huge generated class or tens of thousands of
  // constants.  Treating every owner as an indivisible physical shard leaves
  // most ThinLTO workers idle behind a few outliers.  Form stable owner-local
  // definition units and use deterministic longest-processing-time packing.
  // A unit is a definition together with the callees that exist only for it
  // (nativeSplitClusterRoots), so packing never moves such a callee away from
  // its caller. Directly optimized objects can also import small helpers.
  // ThinLTO's global index handles importing into its own shards.
  llvm::DenseMap<const llvm::GlobalValue *, StringRef> ownerByValue;
  llvm::StringSet<> exported;
  for (const NativePartition &partition : plan.partitions) {
    for (StringRef member : partition.members) {
      llvm::GlobalValue *value = module.getNamedValue(member);
      if (!value)
        return createStringError(inconvertibleErrorCode(),
                                 "physical partition member is missing: %s",
                                 member.str().c_str());
      auto [entry, inserted] = ownerByValue.try_emplace(value, partition.id);
      if (!inserted && entry->second != partition.id)
        return createStringError(
            inconvertibleErrorCode(),
            "physical partition member has multiple owners: %s",
            member.str().c_str());
    }
    for (StringRef symbol : partition.exports) {
      if (!module.getNamedValue(symbol))
        return createStringError(inconvertibleErrorCode(),
                                 "physical partition export is missing: %s",
                                 symbol.str().c_str());
      exported.insert(symbol);
    }
  }

  // LLVM's coroutine split creates resume/destroy/cleanup functions after the
  // physical manifest was frozen. Recover the ramp owner so their stable unit
  // identity does not depend on late module order.
  for (llvm::Function &function : module) {
    if (function.isDeclaration() || ownerByValue.count(&function))
      continue;
    StringRef name = function.getName();
    for (StringRef marker : {".resume", ".destroy", ".cleanup"}) {
      size_t position = name.rfind(marker);
      if (position == StringRef::npos)
        continue;
      llvm::Function *ramp = module.getFunction(name.take_front(position));
      if (ramp && ownerByValue.count(ramp)) {
        ownerByValue[&function] = ownerByValue.lookup(ramp);
        break;
      }
    }
  }

  auto ownerOf = [&](const llvm::GlobalValue *value) {
    StringRef owner = ownerByValue.lookup(value);
    return owner.empty() ? StringRef("primary") : owner;
  };
  // Keep large bodies out of ThinLTO while allowing smaller generated
  // functions to import helpers. Such an outlier is a unit by itself: joining
  // its caller would pull the caller out of ThinLTO too, and its private
  // callees reach it only as the helpers placed below.
  // The split does not rewrite bodies. In particular, an outlier may call
  // the same multi-block evaluator from thousands of dispatch cases.
  llvm::DenseMap<const llvm::Function *, unsigned> functionSizes;
  for (const llvm::Function &function : module)
    if (!function.isDeclaration())
      functionSizes.try_emplace(&function, function.getInstructionCount());
  auto outlier = [&](const llvm::Function &function) {
    return functionSizes.lookup(&function) > 20000;
  };
  llvm::DenseMap<const llvm::Function *, const llvm::Function *> clusterRoots =
      detail::nativeSplitClusterRoots(module, ownerOf, exported, outlier);

  struct SplitUnit {
    std::string key;
    /// The unit's root definition first, then the private callees that
    /// share it.
    SmallVector<const llvm::GlobalValue *, 1> values;
    uint64_t weight = 1;
    bool nativeObject = false;
    bool handOver = false;
  };
  SmallVector<SplitUnit> units;
  llvm::DenseMap<const llvm::GlobalValue *, unsigned> unitOfRoot;
  uint64_t instructionCount = 0;
  for (llvm::GlobalValue &value : module.global_values()) {
    if (value.isDeclaration())
      continue;
    auto *function = dyn_cast<llvm::Function>(&value);
    if (function && clusterRoots.lookup(function) != function)
      continue;
    unitOfRoot[&value] = units.size();
    SplitUnit &unit = units.emplace_back();
    unit.key = ownerOf(&value).str();
    unit.key.push_back('\0');
    unit.key.append(value.getName());
    unit.values.push_back(&value);
    unit.handOver = detail::isHandOverDefinition(value);
    if (function) {
      uint64_t instructions = functionSizes.lookup(function);
      if (!unit.handOver)
        instructionCount += instructions;
      unit.weight = std::max<uint64_t>(1, instructions);
      unit.nativeObject = outlier(*function);
    } else if (auto *global = dyn_cast<llvm::GlobalVariable>(&value))
      unit.weight = detail::estimateNativeGlobalWeight(*global);
  }
  // Private callees join their root's unit, in module order.
  for (llvm::Function &function : module) {
    if (function.isDeclaration())
      continue;
    const llvm::Function *root = clusterRoots.lookup(&function);
    if (root == &function)
      continue;
    SplitUnit &unit = units[unitOfRoot.lookup(root)];
    unit.values.push_back(&function);
    uint64_t instructions = functionSizes.lookup(&function);
    instructionCount += instructions;
    unit.weight += std::max<uint64_t>(1, instructions);
  }
  llvm::sort(units, [](const SplitUnit &lhs, const SplitUnit &rhs) {
    if (lhs.nativeObject != rhs.nativeObject)
      return lhs.nativeObject > rhs.nativeObject;
    if (lhs.handOver != rhs.handOver)
      return lhs.handOver < rhs.handOver;
    return lhs.weight != rhs.weight ? lhs.weight > rhs.weight
                                    : lhs.key < rhs.key;
  });
  // Partition boundaries affect inlining and optimization even with ThinLTO.
  // Derive them from the input rather than the worker count so concurrency
  // changes only scheduling. Keep large designs out of enormous optimization
  // units, while bounding the serial extraction and serialization cost.
  unsigned sizeGroups = static_cast<unsigned>(std::min<uint64_t>(
      32, llvm::divideCeil(instructionCount, UINT64_C(100000))));
  unsigned groupCount =
      std::min<unsigned>(std::max(2u, sizeGroups), units.size());
  SmallVector<uint64_t> groupWeights(groupCount, 0);
  llvm::DenseMap<const llvm::GlobalValue *, unsigned> assignments;
  llvm::DenseSet<unsigned> nativeObjectGroups;
  unsigned nativeUnitCount = llvm::count_if(
      units, [](const SplitUnit &unit) { return unit.nativeObject; });
  unsigned nativeGroupCount = 0;
  if (nativeUnitCount == units.size())
    nativeGroupCount = groupCount;
  else if (nativeUnitCount != 0)
    // Reserve at most one third of the ready queue for direct-O3 outliers.
    // Spread those definitions without consuming every group and disabling
    // ThinLTO for the ordinary importable body of the design.
    nativeGroupCount = std::min(nativeUnitCount, std::max(1u, groupCount / 3));
  for (unsigned group = 0; group != nativeGroupCount; ++group)
    nativeObjectGroups.insert(group);

  auto assignRange = [&](unsigned begin, unsigned end, unsigned firstGroup,
                         unsigned endGroup) {
    for (unsigned index = begin; index != end; ++index) {
      unsigned group = firstGroup;
      for (unsigned candidate = firstGroup + 1; candidate != endGroup;
           ++candidate)
        if (groupWeights[candidate] < groupWeights[group])
          group = candidate;
      for (const llvm::GlobalValue *value : units[index].values)
        assignments[value] = group;
      groupWeights[group] += units[index].weight;
    }
  };
  if (nativeUnitCount != 0)
    assignRange(0, nativeUnitCount, 0, nativeGroupCount);
  if (nativeUnitCount != units.size())
    assignRange(nativeUnitCount, units.size(), nativeGroupCount, groupCount);
  // A direct-O3 outlier is outside the ThinLTO index, so nothing can be
  // imported into it: every call it makes to a small helper defined in another
  // group stays an out-of-line call with full argument marshalling. Keep such
  // helpers in the group of the outlier that calls them most; the helper's
  // other callers still reach it through the linker.
  if (nativeUnitCount != 0 && nativeUnitCount != units.size()) {
    llvm::MapVector<const llvm::GlobalValue *, std::pair<unsigned, uint64_t>>
        affinity;
    for (unsigned index = 0; index != nativeUnitCount; ++index) {
      const auto *caller = dyn_cast<llvm::Function>(units[index].values[0]);
      if (!caller)
        continue;
      unsigned group = assignments.lookup(caller);
      llvm::MapVector<const llvm::Function *, uint64_t> callCounts;
      for (const llvm::Instruction &instruction : llvm::instructions(*caller)) {
        const auto *call = dyn_cast<llvm::CallBase>(&instruction);
        const llvm::Function *callee =
            call ? call->getCalledFunction() : nullptr;
        if (callee && callee != caller && !callee->isDeclaration() &&
            functionSizes.lookup(callee) <= kSmallNativeHelperInstructions)
          ++callCounts[callee];
      }
      for (const auto &[callee, count] : callCounts) {
        auto [entry, inserted] = affinity.insert({callee, {group, count}});
        if (!inserted && count > entry->second.second)
          entry->second = {group, count};
      }
    }
    // Only the helper moves: its own private callees stay with the rest of
    // its unit, so the outlier's group holds just the outlier and its small
    // helpers.
    for (const auto &[callee, choice] : affinity) {
      auto found = assignments.find(callee);
      if (found != assignments.end() &&
          !nativeObjectGroups.contains(found->second))
        found->second = choice.first;
    }
  }

  const bool hasInlineAsm = !module.getModuleInlineAsm().empty();
  // Import a small helper into each other object that calls it, so its callers
  // can inline it wherever balancing put it. An eligible helper had no external
  // identity. The copy only gives the optimizer a body: the helper keeps its
  // one address, which any other reference still names.
  llvm::DenseMap<unsigned, SmallVector<const llvm::Function *>> helperImports;
  // A helper that every caller must inline and whose address nothing takes
  // needs no shared identity either. Each object with a caller gets a private
  // copy, so that no object emits the body after its callers have taken it.
  llvm::SmallPtrSet<const llvm::Function *, 16> replicated;
  // What a copy names in an object that does not own it.
  llvm::DenseSet<const llvm::GlobalValue *> namedByImports;
  if (optimizePartitions && !hasInlineAsm) {
    llvm::MapVector<const llvm::Function *, llvm::SmallSetVector<unsigned, 4>>
        importGroups;
    for (const llvm::Function &helper : module) {
      if (helper.isDeclaration() || !helper.hasLocalLinkage() ||
          !ownerByValue.contains(&helper) || helper.isUsedByMetadata() ||
          functionSizes.lookup(&helper) > kSmallNativeHelperInstructions)
        continue;
      unsigned owner = assignments.lookup(&helper);
      bool onlyInlined = helper.hasFnAttribute(llvm::Attribute::AlwaysInline);
      llvm::SmallSetVector<unsigned, 4> callerGroups;
      auto addCaller = [&](const llvm::Function *function) {
        auto caller = assignments.find(function);
        if (caller != assignments.end() && caller->second != owner)
          callerGroups.insert(caller->second);
      };
      for (const llvm::Use &use : helper.uses()) {
        const auto *call = dyn_cast<llvm::CallBase>(use.getUser());
        if (!call || !call->isCallee(&use)) {
          onlyInlined = false;
          continue;
        }
        const llvm::Function *caller = call->getFunction();
        if (call->isNoInline() || caller == &helper) {
          onlyInlined = false;
          continue;
        }
        addCaller(caller);
        // A checkpoint dispatcher is always inlined. Make its direct
        // eval bodies available where the dispatcher will run, even when
        // the formatter's cold copy changes the partition boundaries.
        if (helper.hasFnAttribute(kEvalBodyFnAttr) &&
            caller->hasFnAttribute(llvm::Attribute::AlwaysInline) &&
            !call->isNoInline())
          for (const llvm::Use &outer : caller->uses())
            if (auto *site = dyn_cast<llvm::CallBase>(outer.getUser());
                site && site->isCallee(&outer))
              addCaller(site->getFunction());
      }
      // ThinLTO imports the shared definition into its own shards.
      if (thinLTO && !onlyInlined)
        callerGroups.remove_if([&](unsigned group) {
          return !nativeObjectGroups.contains(group);
        });
      if ((callerGroups.empty() && !onlyInlined) ||
          !isImportableNativeHelper(helper))
        continue;
      if (onlyInlined)
        replicated.insert(&helper);
      importGroups[&helper] = std::move(callerGroups);
    }
    // A copy calls helpers as well. A replicated one has no shared definition,
    // so it follows its callers' copies.
    for (bool changed = true; changed;) {
      changed = false;
      for (auto &[helper, groups] : importGroups) {
        if (!replicated.contains(helper))
          continue;
        unsigned owner = assignments.lookup(helper);
        for (const llvm::User *user : helper->users()) {
          auto caller =
              importGroups.find(cast<llvm::CallBase>(user)->getFunction());
          if (caller == importGroups.end())
            continue;
          for (unsigned group : caller->second)
            changed |= group != owner && groups.insert(group);
        }
      }
    }
    for (auto &[helper, groups] : importGroups) {
      for (unsigned group : groups)
        helperImports[group].push_back(helper);
      if (groups.empty())
        continue;
      SmallVector<const llvm::Constant *, 8> work;
      llvm::SmallPtrSet<const llvm::Constant *, 16> seen;
      auto add = [&](const llvm::Use &operand) {
        if (auto *constant = dyn_cast<llvm::Constant>(operand);
            constant && seen.insert(constant).second)
          work.push_back(constant);
      };
      for (const llvm::Instruction &instruction : llvm::instructions(*helper))
        for (const llvm::Use &operand : instruction.operands())
          add(operand);
      while (!work.empty()) {
        const llvm::Constant *constant = work.pop_back_val();
        if (auto *global = dyn_cast<llvm::GlobalValue>(constant)) {
          namedByImports.insert(global);
          continue;
        }
        for (const llvm::Use &operand : constant->operands())
          add(operand);
      }
    }
  }

  // Physical balancing can cut any semantic owner boundary. Promote a local
  // definition when another object must name it. A closed reader often has
  // thousands of frame descriptors and helpers used only in their own shard.
  // Keep those private so ordinary constant merging, inlining and DCE still
  // apply even in the direct-codegen partitions.
  auto privateToGroup = [&](const llvm::GlobalValue &definition) {
    auto group = assignments.find(&definition);
    if (group == assignments.end() || definition.isUsedByMetadata() ||
        exported.contains(definition.getName()) ||
        namedByImports.contains(&definition))
      return false;
    SmallVector<const llvm::User *, 8> work(definition.user_begin(),
                                            definition.user_end());
    llvm::SmallPtrSet<const llvm::User *, 8> visited;
    while (!work.empty()) {
      const llvm::User *use = work.pop_back_val();
      const llvm::GlobalValue *owner = dyn_cast<llvm::GlobalValue>(use);
      if (auto instruction = dyn_cast<llvm::Instruction>(use))
        owner = instruction->getFunction();
      if (owner) {
        auto target = assignments.find(owner);
        if (target == assignments.end() || target->second != group->second)
          return false;
      } else {
        if (!isa<llvm::Constant>(use) || use->isUsedByMetadata())
          return false;
        if (visited.insert(use).second)
          llvm::append_range(work, use->users());
      }
    }
    return true;
  };
  SmallVector<llvm::GlobalValue *> localDefinitions;
  for (llvm::GlobalValue &value : module.global_values())
    if (!value.isDeclaration() && value.hasLocalLinkage() &&
        !replicated.contains(dyn_cast<llvm::Function>(&value)) &&
        !(keepPrivateReadDefinitions && !hasInlineAsm && privateToGroup(value)))
      localDefinitions.push_back(&value);
  llvm::sort(localDefinitions,
             [](const llvm::GlobalValue *lhs, const llvm::GlobalValue *rhs) {
               return lhs->getName() < rhs->getName();
             });
  for (llvm::GlobalValue *value : localDefinitions) {
    std::string originalName = value->getName().str();
    if (!value->hasLocalLinkage())
      continue;
    std::string seed = module.getModuleIdentifier();
    seed.push_back('\0');
    seed.append(originalName);
    std::string base = (Twine("__talos_partition_") +
                        utohexstr(xxh3_64bits(StringRef(seed))) + "_" + originalName)
                           .str();
    std::string name = base;
    for (unsigned collision = 0; module.getNamedValue(name); ++collision)
      name = (Twine(base) + "_" + Twine(collision + 1)).str();
    value->setName(name);
    value->setLinkage(llvm::GlobalValue::ExternalLinkage);
    value->setVisibility(llvm::GlobalValue::HiddenVisibility);
  }

  SmallVector<unsigned> groups;
  llvm::DenseMap<unsigned, uint64_t> weights;
  for (unsigned group = 0; group != groupCount; ++group) {
    bool nonempty = llvm::any_of(
        assignments, [&](const auto &entry) { return entry.second == group; });
    if (!nonempty)
      continue;
    groups.push_back(group);
    weights[group] = groupWeights[group];
  }
  return NativeModuleSplitPlan{
      std::move(assignments),        std::move(groups),
      std::move(nativeObjectGroups), std::move(weights),
      std::move(helperImports),      std::move(replicated)};
}

// Declares, on first use, a global that a partition definition references but
// does not own. CloneModule instead declares every symbol of the source module
// in every partition and deletes the unused ones afterwards, which costs
// O(partitions * whole-program symbols) for a large design.
class PartitionDeclarationMaterializer final : public ValueMaterializer {
public:
  PartitionDeclarationMaterializer(llvm::Module &partition,
                                   ValueToValueMapTy &mapping)
      : partition(partition), mapping(mapping) {}

  llvm::Value *materialize(llvm::Value *value) override {
    auto *global = dyn_cast<llvm::GlobalValue>(value);
    if (!global || global->getParent() == &partition)
      return global;
    // An imported body in an already extracted partition names that
    // partition's declarations instead of the original module's globals.
    // Every global keeps one name across partitions, so the name finds this
    // partition's declaration or definition of the same global.
    if (llvm::GlobalValue *local = partition.getNamedValue(global->getName())) {
      mapping[global] = local;
      return local;
    }
    llvm::GlobalValue *declaration;
    if (global->getValueType()->isFunctionTy()) {
      llvm::Function *function = llvm::Function::Create(
          cast<llvm::FunctionType>(global->getValueType()),
          llvm::GlobalValue::ExternalLinkage, global->getAddressSpace(),
          global->getName(), &partition);
      if (auto *source = dyn_cast<llvm::Function>(global)) {
        function->copyAttributesFrom(source);
        // A personality belongs to a definition, not to this declaration.
        function->setPersonalityFn(nullptr);
      }
      declaration = function;
    } else {
      auto *source = dyn_cast<llvm::GlobalVariable>(global);
      auto *variable = new llvm::GlobalVariable(
          partition, global->getValueType(), source && source->isConstant(),
          llvm::GlobalValue::ExternalLinkage, nullptr, global->getName(),
          nullptr, global->getThreadLocalMode(), global->getAddressSpace());
      if (source)
        variable->copyAttributesFrom(source);
      declaration = variable;
    }
    // An alias or another partition's definition is an external reference
    // here; a source declaration keeps its own linkage, e.g. extern_weak.
    declaration->setLinkage(isa<llvm::GlobalObject>(global) &&
                                    global->isDeclaration()
                                ? global->getLinkage()
                                : llvm::GlobalValue::ExternalLinkage);
    mapping[global] = declaration;
    if (auto *object = dyn_cast<llvm::GlobalObject>(global)) {
      SmallVector<std::pair<unsigned, llvm::MDNode *>, 1> attachments;
      object->getAllMetadata(attachments);
      for (auto [kind, node] : attachments)
        cast<llvm::GlobalObject>(declaration)
            ->addMetadata(kind, *MapMetadata(node, mapping, RF_IgnoreMissingLocals,
                                             nullptr, this));
    }
    return declaration;
  }

private:
  llvm::Module &partition;
  ValueToValueMapTy &mapping;
};

void movePartitionComdat(llvm::GlobalObject *object) {
  const llvm::Comdat *comdat = object->getComdat();
  if (!comdat)
    return;
  llvm::Comdat *copy =
      object->getParent()->getOrInsertComdat(comdat->getName());
  copy->setSelectionKind(comdat->getSelectionKind());
  object->setComdat(copy);
}

// Moves the definitions assigned to `group` out of `module`, which the backend
// discards once every group has been taken, and redirects their references to
// declarations of only the globals they use (see
// PartitionDeclarationMaterializer). Moved definitions keep the uses of those
// not yet taken, so every returned partition must outlive `module`'s last move.
std::unique_ptr<llvm::Module>
takeNativeModulePartition(llvm::Module &module,
                          const NativeModuleSplitPlan &plan, unsigned group) {
  auto result = std::make_unique<llvm::Module>(
      (Twine(module.getModuleIdentifier()) + ".partition." + Twine(group))
          .str(),
      module.getContext());
  result->setSourceFileName(module.getSourceFileName());
  result->setDataLayout(module.getDataLayout());
  result->setTargetTriple(module.getTargetTriple());
  result->setModuleInlineAsm(module.getModuleInlineAsm());
  ValueToValueMapTy mapping;
  PartitionDeclarationMaterializer materializer(*result, mapping);
  ValueMapper mapper(mapping, RF_IgnoreMissingLocals, nullptr, &materializer);
  auto selected = [&](const llvm::GlobalValue &value) {
    auto found = plan.assignments.find(&value);
    return found != plan.assignments.end() && found->second == group;
  };

  // Take every owned definition before visiting a body or initializer, so
  // references among them stay direct rather than becoming declarations.
  SmallVector<llvm::GlobalVariable *> variables;
  SmallVector<llvm::Function *> functions;
  SmallVector<llvm::GlobalAlias *> aliases;
  SmallVector<llvm::GlobalIFunc *> ifuncs;
  for (llvm::GlobalVariable &source : module.globals())
    if (selected(source))
      variables.push_back(&source);
  for (llvm::Function &source : module)
    if (selected(source))
      functions.push_back(&source);
  for (llvm::GlobalAlias &source : module.aliases())
    if (selected(source))
      aliases.push_back(&source);
  for (llvm::GlobalIFunc &source : module.ifuncs())
    if (selected(source))
      ifuncs.push_back(&source);
  for (llvm::GlobalVariable *variable : variables) {
    module.removeGlobalVariable(variable);
    result->insertGlobalVariable(variable);
  }
  for (llvm::Function *function : functions) {
    function->removeFromParent();
    result->getFunctionList().push_back(function);
  }
  for (llvm::GlobalAlias *alias : aliases) {
    module.removeAlias(alias);
    result->insertAlias(alias);
  }
  for (llvm::GlobalIFunc *ifunc : ifuncs) {
    module.removeIFunc(ifunc);
    result->insertIFunc(ifunc);
  }

  for (llvm::GlobalVariable *variable : variables) {
    mapper.remapGlobalObjectMetadata(*variable);
    if (variable->hasInitializer())
      variable->setInitializer(mapper.mapConstant(*variable->getInitializer()));
    movePartitionComdat(variable);
  }
  for (llvm::Function *function : functions) {
    mapper.remapFunction(*function);
    movePartitionComdat(function);
  }
  for (llvm::GlobalAlias *alias : aliases)
    if (const llvm::Constant *aliasee = alias->getAliasee())
      alias->setAliasee(mapper.mapConstant(*aliasee));
  for (llvm::GlobalIFunc *ifunc : ifuncs)
    if (const llvm::Constant *resolver = ifunc->getResolver())
      ifunc->setResolver(mapper.mapConstant(*resolver));
  for (const llvm::NamedMDNode &source : module.named_metadata()) {
    llvm::NamedMDNode *node =
        result->getOrInsertNamedMetadata(source.getName());
    for (const llvm::MDNode *operand : source.operands())
      node->addOperand(mapper.mapMDNode(*operand));
  }
  if (auto imports = plan.helperImports.find(group);
      imports != plan.helperImports.end()) {
    // The source module or an earlier extracted partition still owns every
    // helper here. Fill the declaration already used by the current callers.
    for (const llvm::Function *helper : imports->second) {
      auto *copy = cast<llvm::Function>(mapper.mapValue(*helper));
      for (auto [source, dest] : llvm::zip(helper->args(), copy->args()))
        mapping[&source] = &dest;
      SmallVector<llvm::ReturnInst *, 2> returns;
      copy->clearMetadata();
      CloneFunctionInto(copy, helper, mapping,
                        CloneFunctionChangeType::DifferentModule, returns, "",
                        nullptr, nullptr, &materializer);
      copy->setLinkage(plan.replicated.contains(helper)
                           ? llvm::GlobalValue::InternalLinkage
                           : llvm::GlobalValue::AvailableExternallyLinkage);
    }
  }
  return result;
}

LogicalResult addMinimalMain(ModuleOp module) {
  if (module.lookupSymbol("main"))
    return success();
  OpBuilder builder(module.getContext());
  builder.setInsertionPointToEnd(module.getBody());
  Location location = module.getLoc();
  mlir::Type i32 = builder.getI32Type();
  auto main = LLVM::LLVMFuncOp::create(
      builder, location, "main", LLVM::LLVMFunctionType::get(i32, {}, false));
  Block *entry = main.addEntryBlock(builder);
  builder.setInsertionPointToStart(entry);
  mlir::Value zero = LLVM::ConstantOp::create(builder, location, i32,
                                              builder.getI32IntegerAttr(0));
  LLVM::ReturnOp::create(builder, location, zero);
  return success();
}

static bool literalFormatMayReadNetStrength(StringRef format) {
  size_t offset = 0;
  while ((offset = format.find('%', offset)) != StringRef::npos) {
    ++offset;
    if (offset == format.size())
      return false;
    if (format[offset] == '%') {
      ++offset;
      continue;
    }
    for (; offset != format.size(); ++offset) {
      char character = format[offset];
      if (character == 'v' || character == 'V')
        return true;
      if (llvm::isAlpha(character)) {
        ++offset;
        break;
      }
    }
  }
  return false;
}

static bool formattedOutputMayReadNetStrength(ValueRange items,
                                              ArrayRef<int32_t> itemFlags,
                                              bool literalBytesAreFormats) {
  if (!llvm::any_of(itemFlags, [](int32_t flags) {
        return (flags & TALOS_RT_OUTPUT_ITEM_NET) != 0;
      }))
    return false;

  unsigned itemIndex = 0;
  for (int32_t flags : itemFlags) {
    unsigned operands = talos_rt_output_item_operands(flags);
    if (operands > items.size() - itemIndex)
      return true;
    itemIndex += operands;
    // An item of several operands is no format.
    if (operands != 1)
      continue;
    mlir::Value item = items[itemIndex - 1];
    bool explicitFormat = (flags & TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT) != 0;
    if (isa<talos::sim::StringType>(item.getType()) && explicitFormat)
      return true;
    if (!isa<talos::sim::BytesType>(item.getType()) ||
        (!literalBytesAreFormats && !explicitFormat))
      continue;
    auto constant = item.getDefiningOp<talos::sim::SimBytesConstantOp>();
    if (!constant || literalFormatMayReadNetStrength(constant.getValue()))
      return true;
  }
  return false;
}

LogicalResult
lowerToLLVM(ModuleOp module, TargetMachine &targetMachine, StringRef triple,
            bool bytecode, StringRef vpi, StringRef bytecodeScope,
            talos::schedule::NativeSchedulerMode nativeScheduler,
            talos::analysis::NativeRankStrategy rankStrategy, uint32_t optLevel,
            bool planSemanticPartitions, bool timing, bool verifyEach,
            const PassIRDumpOptions &irDump, PassFailureRecord *passFailure) {
  if (bytecode && nativeScheduler == talos::schedule::NativeSchedulerMode::Auto)
    nativeScheduler = talos::schedule::NativeSchedulerMode::Generic;
  module->setAttr("llvm.target_triple",
                  StringAttr::get(module.getContext(), triple));
  module->setAttr(
      "llvm.data_layout",
      StringAttr::get(
          module.getContext(),
          targetMachine.createDataLayout().getStringRepresentation()));
  native::set<native::OptimizationLevel>(
      module, IntegerAttr::get(mlir::IntegerType::get(module.getContext(), 32),
                               optLevel));
  mlir::PassManager manager(module.getContext());
  // Coroutine lowering verifies its final module explicitly. Avoid repeating
  // whole-module verification at every intermediate preparation stage.
  manager.enableVerifier(verifyEach);
  if (timing)
    manager.enableTiming();
  addPassIRDump(manager, irDump);
  recordPassFailure(manager, passFailure);
  if (timing)
    native::mark<native::DebugTiming>(module);
  else
    native::remove<native::DebugTiming>(module);
  // Export bridges must be part of both executable representations. The
  // materializer is a no-op for ordinary designs, preserving their exact IR.
  if (dpi::has<dpi::HasExports>(module) &&
      failed(materializeDPIExportBridges(module)))
    return failure();
  bool hasLanguageOverride = false;
  bool hasDriverNBA = false;
  bool hasDelayedNet = false;
  bool hasInertialDriver = false;
  bool hasContinuousUpdate = false;
  bool hasPassSwitch = false;
  bool hasPulledNet = false;
  bool hasClockOccurrenceCondition = false;
  bool hasEventSnapshots = false;
  module.walk([&](mlir::Operation *operation) {
    if (mlir::isa<talos::sim::SimOverrideOp, talos::sim::SimDynamicOverrideOp,
                  talos::sim::SimReleaseOverrideOp>(operation))
      hasLanguageOverride = true;
    if (auto enqueue = mlir::dyn_cast<talos::sim::SimNBAEnqueueOp>(operation))
      hasDriverNBA |=
          mlir::isa<talos::sim::DriverType>(enqueue.getDestination().getType());
    if (auto net = mlir::dyn_cast<talos::sim::SimNetDeclOp>(operation)) {
      hasDelayedNet |= static_cast<bool>(net.getPropagationDelays());
      using Resolution = talos::sim::NetResolutionKind;
      hasPulledNet |=
          llvm::is_contained({Resolution::Tri0, Resolution::Tri1,
                              Resolution::Supply0, Resolution::Supply1},
                             net.getResolutionKind());
    }
    if (auto update =
            mlir::dyn_cast<talos::sim::SimContinuousUpdateOp>(operation)) {
      // Inertial comparisons read canonical state even in a native-only
      // design. A mixed target also needs the runtime's net topology.
      hasContinuousUpdate = true;
      hasInertialDriver |=
          llvm::any_of(update.getTargets(), [](mlir::Value target) {
            return mlir::isa<talos::sim::DriverType>(target.getType());
          });
    }
    // A net path resolves the module's drivers in the runtime. Generic
    // native designs need the same topology even without a gate delay.
    if (auto path =
            mlir::dyn_cast<talos::sim::SimProceduralPathRegisterOp>(operation))
      hasInertialDriver |=
          mlir::isa<talos::sim::NetType>(path.getDestination().getType());
    hasInertialDriver |=
        mlir::isa<talos::sim::SimDriverDriveInertialOp,
                  talos::sim::SimDriverDriveInertialStrengthPairOp>(operation);
    hasPassSwitch |= mlir::isa<talos::sim::SimPassSwitchDeclOp>(operation);
    if (auto wait = mlir::dyn_cast<talos::sim::SimSuspendClockSetOp>(operation))
      hasClockOccurrenceCondition |= !wait.getConditions().empty();
    hasEventSnapshots |=
        mlir::isa<talos::sim::SimEventSnapshotRegisterOp>(operation);
  });
  bool requiresStateSync = vpi != "off" || hasLanguageOverride ||
                           hasContinuousUpdate || hasDriverNBA ||
                           hasDelayedNet || hasInertialDriver ||
                           hasClockOccurrenceCondition || hasEventSnapshots;
  // A switch passes the value of a tri0, tri1 or supply net on from the start
  // (IEEE 1800-2023 28.8). The initial planes hold each net's own value only.
  bool resolveInitialDrivers =
      hasInertialDriver || (hasPassSwitch && hasPulledNet);
  ::talos::schedule::set<::talos::schedule::Field::NativeScheduler>(
      module, talos::schedule::NativeSchedulerModeAttr::get(module.getContext(),
                                                            nativeScheduler));
  // Hybrid AOT keeps bytecode available as the canonical implementation for
  // fragments that cannot be scheduled statically and for writable VPI
  // transition stages. The shared process frame lets those fragments return
  // to native execution at a continuation boundary without copying state.
  bool evalScheduler =
      nativeScheduler == talos::schedule::NativeSchedulerMode::Eval;
  bool needsHybridBytecode =
      nativeScheduler != talos::schedule::NativeSchedulerMode::Generic;
  bool needsSampledStatePlan = false;
  module.walk(
      [&](talos::sim::SimSampledReadOp) { needsSampledStatePlan = true; });
  bool needsWaveformMetadata = false;
  bool needsNetDriverTopology = hasPassSwitch;
  module.walk([&](mlir::Operation *operation) {
    needsWaveformMetadata |=
        mlir::isa<talos::sim::SimDumpOpenOp, talos::sim::SimDumpOpenStringOp,
                  talos::sim::SimDumpTimescaleOp, talos::sim::SimDumpVarsOp,
                  talos::sim::SimDumpAllOp, talos::sim::SimDumpControlOp,
                  talos::sim::SimDumpLimitOp, talos::sim::SimDumpFlushOp,
                  talos::sim::SimDumpPortsOp,
                  talos::sim::SimDumpPortsControlOp>(operation);
    needsNetDriverTopology |=
        mlir::isa<talos::sim::SimNetCountDriversOp>(operation);
    if (auto read = mlir::dyn_cast<talos::sim::SimMonitorReadOp>(operation))
      needsNetDriverTopology |=
          read.getKind() == talos::sim::MonitorReadKind::Strength;
    if (auto display = mlir::dyn_cast<talos::sim::SimDisplayOp>(operation))
      needsNetDriverTopology |= formattedOutputMayReadNetStrength(
          display.getItems(), display.getItemFlags(), true);
    if (auto format =
            mlir::dyn_cast<talos::sim::SimStringOutputFormatOp>(operation))
      needsNetDriverTopology |= formattedOutputMayReadNetStrength(
          format.getItems(), format.getItemFlags(), true);
  });
  // The query reads raw driver contributions through the runtime. Bind the
  // generated native planes even when no force/VPI feature otherwise needs
  // canonical state synchronization.
  requiresStateSync |= needsNetDriverTopology;
  bool needsSAIFReference = saif::has<saif::Output>(module);
  bool needsDesignEncoding =
      needsSAIFReference || bytecode || bytecodeScope == "all" ||
      needsHybridBytecode || vpi != "off" || hasLanguageOverride ||
      needsWaveformMetadata || hasDriverNBA || hasDelayedNet ||
      hasInertialDriver || needsNetDriverTopology;
  bool needsStandaloneStatePlan =
      needsSampledStatePlan || hasClockOccurrenceCondition || hasEventSnapshots;
  requiresStateSync |= needsStandaloneStatePlan && !needsDesignEncoding;
  // The generated scheduler main places these startup steps around its root
  // spawn (lowerNativeStartupLifecycle expands them before translation).
  native::remove<native::StartupStateSync>(module);
  native::remove<native::StartupResolveInitialDrivers>(module);
  native::remove<native::StartupVpi>(module);
  if (requiresStateSync)
    native::mark<native::StartupStateSync>(module);
  if (requiresStateSync && resolveInitialDrivers)
    native::mark<native::StartupResolveInitialDrivers>(module);
  if (vpi != "off")
    native::mark<native::StartupVpi>(module);
  // Both tiers share the polls that bound garbage between collections, so
  // place them before bytecode is frozen.
  manager.addPass(createTalosSimInsertGCPollsPass());
  // The storage bits expected to hold X/Z in steady state are inferred from
  // the canonical design, which bytecode freezes next; native versioning
  // loads them as a constant X while the unknown summary confirms them.
  if (optLevel > 0) {
    TalosSimAnnotateSteadyUnknownPassOptions steadyUnknown;
    steadyUnknown.vpi = vpi.str();
    manager.nest<talos::sim::SimDesignOp>().addPass(
        createTalosSimAnnotateSteadyUnknownPass(steadyUnknown));
  }
  // Drivers whose slot mirrors their net: the bytecode image tells the
  // runtime to read the net for them, and native drives skip the store.
  // Record the fact on the exact design bytecode freezes.
  auto markContributionMirrors = [&] {
    if (optLevel == 0)
      return;
    TalosSimMarkContributionMirrorsPassOptions mirrors;
    mirrors.vpi = vpi.str();
    manager.nest<talos::sim::SimDesignOp>().addPass(
        createTalosSimMarkContributionMirrorsPass(mirrors));
  };
  if (needsDesignEncoding) {
    // Bytecode and native lowering must observe the same suspension-safe SSA
    // shape. The coroutine pass also runs this canonicalization for native
    // lowering, but bytecode is frozen before that pass starts.
    // Bytecode frames, like native ones, release automatic storage after its
    // last use; the native pipeline skips the allocations released here. As
    // there, the releases are placed before the CFG is threaded, so a
    // release after a suspension uses the threaded reference. Bytecode keeps
    // every automatic on the heap, so it also releases the private local
    // storage native lowering keeps on its stack (6.21). That storage is
    // never live across a suspension, so its releases are placed after the
    // CFG is threaded and erased with their edge blocks once bytecode is
    // frozen: native lowering is unchanged.
    OpPassManager &designManager = manager.nest<talos::sim::SimDesignOp>();
    OpPassManager &functionManager =
        designManager.nest<talos::sim::SimFuncOp>();
    functionManager.addPass(createTalosSimInstrumentReferenceLifetimesPass());
    functionManager.addPass(createTalosSimThreadProcessCFGPass());
    TalosSimInstrumentReferenceLifetimesPassOptions bytecodeLocal;
    bytecodeLocal.bytecodeLocal = true;
    functionManager.addPass(
        createTalosSimInstrumentReferenceLifetimesPass(bytecodeLocal));
    markContributionMirrors();
    EncodeTalosSimToBytecodePassOptions options;
    options.vpi = vpi.str();
    options.requireBytecode = bytecode;
    options.pruneNative = !needsSAIFReference && bytecodeScope == "required" &&
                          needsHybridBytecode;
    manager.addPass(createEncodeTalosSimToBytecodePass(options));
    manager.nest<talos::sim::SimDesignOp>()
        .nest<talos::sim::SimFuncOp>()
        .addPass(createTalosSimEraseBytecodeOwnerReleasesPass());
  } else if (needsStandaloneStatePlan) {
    SmallVector<talos::sim::SimDesignOp> designs;
    sim::forEachDesignOp(module, [&](talos::sim::SimDesignOp design) {
      designs.push_back(design);
    });
    if (designs.size() != 1)
      return module.emitError(
          "native-state planning requires exactly one simulation design");
    FailureOr<SimulationSampledStatePlan> plan =
        planSimulationSampledState(designs.front());
    if (failed(plan))
      return failure();
    OpBuilder builder(module.getContext());
    runtime::setExecutionFlags(
        module, static_cast<runtime::ExecutionFlags>(plan->executionFlags));
    runtime::set<runtime::StateBits>(
        module, builder.getI64IntegerAttr(plan->stateBitCount));
    SmallVector<int64_t> sampledRanges;
    sampledRanges.reserve(plan->ranges.size() * 2);
    for (const SimulationSampledRange &range : plan->ranges) {
      sampledRanges.push_back(static_cast<int64_t>(range.bitOffset));
      sampledRanges.push_back(static_cast<int64_t>(range.bitWidth));
    }
    runtime::set<runtime::SampledRanges>(
        module, builder.getDenseI64ArrayAttr(sampledRanges));
  }
  if (!needsDesignEncoding)
    markContributionMirrors();
  // Native region bodies may diverge from their already-frozen bytecode
  // fallback after this point. Keep the generic scheduler as an untouched
  // oracle and apply AOT-only next-state rewrites only when the hybrid image
  // provides the deoptimization implementation.
  if (needsHybridBytecode || evalScheduler)
    manager.nest<sim::SimDesignOp>().addPass(
        createTalosSimOptimizeNativeRegionsPass());
  // Partition metadata is a native ELF object/ThinLTO contract. In
  // particular, wasm32 keeps its current single-module lowering and staged
  // wasm-object runtime even when the source design is large.
  if (planSemanticPartitions)
    manager.nest<talos::sim::SimDesignOp>().addPass(
        createTalosSimPlanNativePartitionsPass());
  buildSimulationToLLVMCoroutinePipeline(manager, true, true, rankStrategy);
  if (failed(manager.run(module)))
    return failure();
  return addMinimalMain(module);
}

// Lower the live-context query after partition sizing. Its expansion should
// not move unrelated generated bodies between partitions.
LogicalResult inlineLiveTerminationQueries(llvm::Module &module) {
  auto *query = module.getFunction(getNativeRuntimeSymbol(
      NativeRuntimeEntry::SchedulerTerminationRequested));
  if (!query)
    return success();

  SmallVector<llvm::CallInst *> calls;
  for (llvm::User *user : query->users())
    if (auto *call = dyn_cast<llvm::CallInst>(user);
        call && call->getCalledFunction() == query &&
        call->getAttributes().hasParamAttr(0, llvm::Attribute::NonNull))
      calls.push_back(call);
  if (calls.empty())
    return success();

  constexpr StringLiteral offsetName = "talos_rt_v1_scheduler_finish_offset";
  llvm::Type *wordType = llvm::Type::getInt32Ty(module.getContext());
  llvm::GlobalVariable *offset = module.getNamedGlobal(offsetName);
  if (module.getNamedValue(offsetName) &&
      (!offset || !offset->isDeclaration() || !offset->isConstant() ||
       offset->getValueType() != wordType)) {
    errs() << "talos: error: expected a runtime offset declaration for "
           << offsetName << '\n';
    return failure();
  }
  Align alignment = module.getDataLayout().getABITypeAlign(wordType);
  if (!offset) {
    offset = new llvm::GlobalVariable(module, wordType, /*isConstant=*/true,
                                      llvm::GlobalValue::ExternalLinkage,
                                      /*Initializer=*/nullptr, offsetName);
    offset->setDSOLocal(true);
    offset->setAlignment(alignment);
  }
  for (llvm::CallInst *call : calls) {
    llvm::IRBuilder<> builder(call);
    auto *displacement = builder.CreateAlignedLoad(wordType, offset, alignment);
    auto *address =
        builder.CreateGEP(builder.getInt8Ty(), call->getArgOperand(0),
                          displacement);
    auto *word = builder.CreateAlignedLoad(wordType, address, alignment);
    word->setAtomic(llvm::AtomicOrdering::Monotonic);
    // Entering the Final region consumes the pending bit of the latch.
    constexpr uint32_t pendingBit = 1;
    call->replaceAllUsesWith(builder.CreateAnd(word, pendingBit));
    call->eraseFromParent();
  }
  return success();
}

LogicalResult optimizeLLVMModule(llvm::Module &module,
                                 TargetMachine &targetMachine,
                                 uint32_t optLevel) {
  if (verifyModule(module, &errs())) {
    errs() << "talos: error: invalid LLVM IR before native optimization\n";
    return failure();
  }
  // LLVM's library defaults leave SLP disabled. Match Clang's O2/O3 policy:
  // lowered hardware contains independent scalar lanes even without loops.
  PipelineTuningOptions tuning;
  tuning.SLPVectorization = optLevel >= 2;
  PassBuilder builder(&targetMachine, tuning);
  LoopAnalysisManager loopAnalyses;
  FunctionAnalysisManager functionAnalyses;
  CGSCCAnalysisManager cgsccAnalyses;
  llvm::ModuleAnalysisManager moduleAnalyses;
  builder.registerModuleAnalyses(moduleAnalyses);
  builder.registerCGSCCAnalyses(cgsccAnalyses);
  builder.registerFunctionAnalyses(functionAnalyses);
  builder.registerLoopAnalyses(loopAnalyses);
  builder.crossRegisterProxies(loopAnalyses, functionAnalyses, cgsccAnalyses,
                               moduleAnalyses);
  registerTalosLLVMPasses(builder);
  OptimizationLevel level = getLLVMOptLevel(optLevel);
  ModulePassManager passes = optLevel == 0
                                 ? builder.buildO0DefaultPipeline(level)
                                 : builder.buildPerModuleDefaultPipeline(level);
  passes.addPass(
      createModuleToFunctionPassAdaptor(RestoreWideIntegerCodegenPass()));
  // Infer fallthroughs from the optimized control flow before codegen.
  passes.addPass(ClockedGuardLayoutPass());
  passes.run(module, moduleAnalyses);
  // Keep scalar sharing and vectorization across updates, then bound the
  // native register allocator's view without introducing spilled SSA outputs.
  if (optLevel >= 3 && targetMachine.getTargetTriple().isAArch64()) {
    moduleAnalyses.invalidate(
        module, ClockedKernelOutliningPass().run(module, moduleAnalyses));
    // Large clocked evaluators traverse the same guard chain on every edge.
    // Keep their entry on a cache-line boundary without padding small helpers.
    for (llvm::Function &function : module)
      if (function.hasFnAttribute(kClockedKernelFnAttr) &&
          function.hasFnAttribute(kEvalBodyFnAttr) &&
          function.getInstructionCount() >= 256 &&
          function.getAlign().valueOrOne() < Align(64))
        function.setAlignment(Align(64));
  }
  if (verifyModule(module, &errs())) {
    errs() << "talos: error: invalid LLVM IR after native optimization\n";
    return failure();
  }
  return success();
}

/// Preserve the native subtarget across serialized bitcode and LTO. A target
/// machine controls the local optimization pipeline, but LLD reconstructs its
/// own target machines when it consumes bitcode. Match Clang's -march=native
/// contract by putting the detected CPU and feature set on every executable
/// function as well.
static void
applyNativeFunctionTargetAttributes(llvm::Module &module,
                                    const TargetMachine &targetMachine) {
  StringRef cpu = targetMachine.getTargetCPU();
  StringRef features = targetMachine.getTargetFeatureString();
  for (llvm::Function &function : module) {
    if (function.isIntrinsic() || function.isDeclaration())
      continue;
    function.addFnAttr("target-cpu", cpu);
    function.addFnAttr("target-features", features);
  }
}

/// Generated code never throws, and nothing unwinds through it: the runtime
/// is built without exceptions and catches none, so an exception escaping
/// foreign code (a DPI import) terminates the process with or without unwind
/// tables. On ELF a nounwind function without uwtable needs no .eh_frame
/// entry. Other object formats keep their unwind information (Windows walks
/// stacks through .pdata).
static void markGeneratedFunctionsNoUnwind(llvm::Module &module) {
  if (!module.getTargetTriple().isOSBinFormatELF())
    return;
  for (llvm::Function &function : module)
    if (!function.isDeclaration())
      function.setDoesNotThrow();
}

LogicalResult lowerLLVMCoroutines(llvm::Module &module,
                                  TargetMachine &targetMachine,
                                  bool optimizeFrame) {
  PassBuilder builder(&targetMachine);
  LoopAnalysisManager loopAnalyses;
  FunctionAnalysisManager functionAnalyses;
  CGSCCAnalysisManager cgsccAnalyses;
  llvm::ModuleAnalysisManager moduleAnalyses;
  builder.registerModuleAnalyses(moduleAnalyses);
  builder.registerCGSCCAnalyses(cgsccAnalyses);
  builder.registerFunctionAnalyses(functionAnalyses);
  builder.registerLoopAnalyses(loopAnalyses);
  builder.crossRegisterProxies(loopAnalyses, functionAnalyses, cgsccAnalyses,
                               moduleAnalyses);
  ModulePassManager passes;
  passes.addPass(CoroEarlyPass());
  CGSCCPassManager coroutinePasses;
  coroutinePasses.addPass(CoroSplitPass(optimizeFrame));
  passes.addPass(
      createModuleToPostOrderCGSCCPassAdaptor(std::move(coroutinePasses)));
  passes.addPass(CoroCleanupPass());
  // Preserve the wide-shift loop policy when LLD optimizes these LTO modules.
  if (optimizeFrame)
    passes.addPass(
        createModuleToFunctionPassAdaptor(LimitWideIntegerVectorizationPass()));
  passes.run(module, moduleAnalyses);
  if (verifyModule(module, &errs())) {
    errs() << "talos: error: invalid LLVM IR after coroutine lowering\n";
    return failure();
  }
  for (const llvm::Function &function : module)
    if (function.isIntrinsic() &&
        function.getName().starts_with("llvm.coro.") && !function.use_empty()) {
      errs() << "talos: error: coroutine lowering left live intrinsic '"
             << function.getName() << "'\n";
      return failure();
    }
  return success();
}

namespace {

// Large native kernels need GlobalISel to bound selection time. The outlined
// groups and bounded functions on odd-lane integer vectors benefit from
// SelectionDAG's code quality, and sub-byte-lane vector code needs it at any
// size (talos::preferSelectionDAG). Use the backend's existing fallback before
// translating these functions.
class SelectOutlinedKernelsPass : public MachineFunctionPass {
public:
  static char ID;
  SelectOutlinedKernelsPass() : MachineFunctionPass(ID) {}
  StringRef getPassName() const override {
    return "Select outlined clocked kernels and odd-lane vector code with "
           "SelectionDAG";
  }
  bool runOnMachineFunction(MachineFunction &function) override {
    if (!talos::preferSelectionDAG(function.getFunction()))
      return false;
    function.getProperties().set(
        MachineFunctionProperties::Property::FailedISel);
    return true;
  }
};

char SelectOutlinedKernelsPass::ID = 0;
static RegisterPass<SelectOutlinedKernelsPass>
    selectOutlinedKernels("talos-select-outlined-kernels",
                          "Select outlined clocked kernels and odd-lane "
                          "vector code with SelectionDAG",
                          false, false);

class KernelCodegenPassManager : public legacy::PassManager {
public:
  explicit KernelCodegenPassManager(const llvm::Module &module)
      : hasGroups(llvm::any_of(module, [](const llvm::Function &function) {
          return talos::preferSelectionDAG(function);
        })) {}

private:
  void add(llvm::Pass *pass) override {
    if (hasGroups) {
      const llvm::PassInfo *info =
          llvm::PassRegistry::getPassRegistry()->getPassInfo(pass->getPassID());
      if (info && info->getPassArgument() == "irtranslator")
        legacy::PassManager::add(new SelectOutlinedKernelsPass());
    }
    legacy::PassManager::add(pass);
  }
  bool hasGroups;
};

} // namespace

/// Turns off, for the whole process, the branches that kNoSelectToBranchOption
/// describes. LLD resets the options of LLVM, so do this for each compilation.
static void disableSelectToBranch() {
  llvm::cl::Option *option =
      llvm::cl::getRegisteredOptions().lookup(kNoSelectToBranchOption);
  if (!option)
    llvm::report_fatal_error(Twine("LLVM has no option ") +
                             kNoSelectToBranchOption);
  if (option->getNumOccurrences() == 0)
    option->addOccurrence(/*pos=*/0, option->ArgStr, "true");
}

LogicalResult writeObject(llvm::Module &module, TargetMachine &targetMachine,
                          StringRef path, StringRef description) {
  std::error_code error;
  raw_fd_ostream output(path, error, sys::fs::OF_None);
  if (error) {
    errs() << "talos: error: could not create object '" << path
           << "': " << error.message() << '\n';
    return failure();
  }
  KernelCodegenPassManager codegen(module);
  if (targetMachine.addPassesToEmitFile(codegen, output, nullptr,
                                        CodeGenFileType::ObjectFile)) {
    errs() << "talos: error: " << description
           << " target cannot emit objects\n";
    return failure();
  }
  codegen.run(module);
  output.flush();
  if (output.has_error()) {
    errs() << "talos: error: failed while writing object '" << path
           << "': " << output.error().message() << '\n';
    output.clear_error();
    return failure();
  }
  return success();
}

LogicalResult writeBitcode(llvm::Module &module, StringRef path) {
  dropFunctionRoleAttributes(module);
  std::error_code error;
  raw_fd_ostream output(path, error, sys::fs::OF_None);
  if (error) {
    errs() << "talos: error: could not create bitcode '" << path
           << "': " << error.message() << '\n';
    return failure();
  }
  AssignGUIDPass::runOnModule(module);
  ProfileSummaryInfo profileSummary(module);
  ModuleSummaryIndex index =
      buildModuleSummaryIndex(module, nullptr, &profileSummary);
  WriteBitcodeToFile(module, output, false, &index, true);
  output.flush();
  if (output.has_error()) {
    errs() << "talos: error: failed while writing bitcode '" << path
           << "': " << output.error().message() << '\n';
    output.clear_error();
    return failure();
  }
  return success();
}

} // namespace

LogicalResult configureTargetLayout(ModuleOp module, TargetKind target) {
  auto backend = createTargetBackend(target);
  if (!backend)
    return module.emitError("requested code-generation target is unavailable");
  std::string error;
  auto machine = backend->createTargetMachine(error, 0);
  if (!machine)
    return module.emitError() << "cannot obtain target data layout: " << error;
  module->setAttr("llvm.target_triple",
                  StringAttr::get(module.getContext(), backend->getTriple()));
  module->setAttr(
      "llvm.data_layout",
      StringAttr::get(module.getContext(),
                      machine->createDataLayout().getStringRepresentation()));
  return success();
}

LogicalResult emitTargetOutput(ModuleOp module,
                               const NativeOutputOptions &options) {
  std::unique_ptr<TargetBackend> backend = createTargetBackend(options.target);
  if (!backend) {
    errs() << "talos: error: this build does not include the requested "
              "code-generation target\n";
    return failure();
  }

  std::string targetError;
  bool graphRequiresBytecode = false;
  sim::forEachDesignOp(module, [&](talos::sim::SimDesignOp design) {
    talos::schedule::ComputeGraphAttr graph = design.getComputeGraphAttr();
    if (!graph)
      return;
    for (mlir::Attribute attribute : graph.getNodes())
      if (auto fragment =
              mlir::dyn_cast<talos::schedule::ComputeFragmentAttr>(attribute))
        graphRequiresBytecode |=
            fragment.getTier() == talos::schedule::ComputeTierKind::Bytecode;
  });
  bool useBytecode = options.bytecode || graphRequiresBytecode;

  // A forced or graph-selected bytecode executable uses native code only for
  // scheduler glue, runtime entry points, and optional foreign-call thunks.
  // The SystemVerilog bodies have already gone through the requested
  // simulation optimization pipeline before being frozen into bytecode.
  // Running LLVM's aggressive optimizer over their unreachable native
  // fallback copies dominates large library builds without changing bytecode
  // execution, so keep the host shell deliberately cheap.
  uint32_t hostOptLevel = useBytecode ? 0 : options.optLevel;
  disableSelectToBranch();
  std::unique_ptr<TargetMachine> targetMachine =
      backend->createTargetMachine(targetError, hostOptLevel);
  if (!targetMachine) {
    errs() << "talos: error: could not create " << backend->getDescription()
           << " target: " << targetError << '\n';
    return failure();
  }
  std::optional<talos::schedule::NativeSchedulerMode> nativeScheduler =
      talos::schedule::symbolizeNativeSchedulerMode(options.nativeScheduler);
  if (!nativeScheduler) {
    errs() << "talos: error: invalid native scheduler mode\n";
    return failure();
  }
  // Reject unprofitable auto candidates before bytecode materialization.  A
  // profitable candidate remains Auto: coroutine lowering has the physical
  // state layout, exact fanout, and direct fragments needed to decide whether
  // the generated periodic eval form is actually materializable.  Converting
  // Auto to Eval here would incorrectly make that later proof mandatory for
  // ordinary non-periodic designs.
  if (*nativeScheduler == talos::schedule::NativeSchedulerMode::Auto &&
      useBytecode) {
    *nativeScheduler = talos::schedule::NativeSchedulerMode::Generic;
  } else if (*nativeScheduler == talos::schedule::NativeSchedulerMode::Auto &&
             !useBytecode) {
    // Toggle coverage and SAIF record every committed transition, which the
    // generated eval form does not publish (NativeSchedulePasses.cpp), so a
    // design with such an observer never runs it. Decline it before the
    // admission below, so static supersteps are planned for that admission.
    bool observesTransitions = false;
    module.walk([&](Operation *operation) {
      if (isa<talos::sim::SimStorageDeclOp, talos::sim::SimNetDeclOp>(
              operation) &&
          talos::sim::hasTransitionObservers(operation)) {
        observesTransitions = true;
        return WalkResult::interrupt();
      }
      return WalkResult::advance();
    });
    if (observesTransitions) {
      native::reportFallback(module, {"eval-disabled",
                                      "transition-observers",
                                      {},
                                      module.getLoc(),
                                      std::nullopt,
                                      {}});
      talos::schedule::set<talos::schedule::Field::NativeSchedulerEvalDeclined>(
          module, UnitAttr::get(module.getContext()));
    }
    // Static supersteps were planned for the eval admission; plan them again
    // for the actors the AOT admission admits.
    auto replanSupersteps = [&]() -> LogicalResult {
      bool plannedSupersteps = false;
      sim::forEachDesignOp(module, [&](talos::sim::SimDesignOp design) {
        plannedSupersteps |=
            talos::schedule::has<talos::schedule::metadata::staticSuperstep>(
                design);
      });
      if (!plannedSupersteps)
        return success();
      mlir::PassManager superstep(module.getContext());
      superstep.nest<talos::sim::SimDesignOp>().addPass(
          createTalosSimPlanStaticSuperstepPass());
      return superstep.run(module);
    };
    talos::analysis::NativeAOTAnalysis aot =
        talos::analysis::NativeAOTAnalysis::compute(module);
    if (options.timing) {
      errs() << "talos native eligibility: eligible=" << aot.isEligible()
             << " fully_eligible=" << aot.isFullyEligible()
             << " cost_effective=" << aot.isAOTCostEffective()
             << " native_cost=" << aot.getNativeGraphCost()
             << " total_cost=" << aot.getTotalGraphCost()
             << " excluded_actor_cost=" << aot.getExcludedActorCost()
             << " excluded_block_cost=" << aot.getExcludedBlockCost() << '\n';
      for (StringRef reason : aot.getReasons())
        errs() << "talos native boundary: " << reason << '\n';
      // A fragment can touch several reasons, so these costs may overlap and
      // do not sum to the withheld total. They identify which boundary holds
      // the most graph cost, which the reason list alone does not.
      for (const talos::analysis::NativeAOTBoundaryCost &entry :
           aot.getBoundaryCosts())
        errs() << "talos native boundary cost: cost=" << entry.cost
               << " fragments=" << entry.fragments << " actors=" << entry.actors
               << " reason=" << entry.reason << '\n';
    }
    if (!aot.isEligible() || !aot.isAOTCostEffective()) {
      // The plan above may become an eval plan, so it keeps on the runtime
      // what an eval plan cannot own, such as a process that enables a task.
      // When that leaves no profitable plan, the AOT plan, which keeps those
      // processes native, may still schedule the whole design.
      talos::schedule::set<
          talos::schedule::Field::NativeSchedulerEvalDeclined>(
          module, UnitAttr::get(module.getContext()));
      bool completeAOT =
          talos::analysis::NativeAOTAnalysis::compute(module).isFullyEligible();
      if (options.timing)
        errs() << "talos native eligibility without eval plan: fully_eligible="
               << completeAOT << '\n';
      if (!completeAOT) {
        talos::schedule::remove<
            talos::schedule::Field::NativeSchedulerEvalDeclined>(module);
        *nativeScheduler = talos::schedule::NativeSchedulerMode::Generic;
        if (!aot.isEligible())
          native::reportFallback(
              module,
              {"aot-disabled", "no-generated-executor", {}, {}, {}, {}});
        for (const auto &blocker : aot.getDesignBlockers()) {
          auto owner = blocker.operation
                           ? dyn_cast<sim::SimFuncOp>(blocker.operation)
                           : sim::SimFuncOp{};
          if (blocker.operation && !owner)
            owner = blocker.operation->getParentOfType<sim::SimFuncOp>();
          sim::reportProcessFallback(
              module, "aot-disabled", blocker.reason, owner,
              blocker.operation
                  ? std::optional<Location>(blocker.operation->getLoc())
                  : std::nullopt,
              {});
        }
      } else if (failed(replanSupersteps())) {
        return failure();
      }
    } else if (observesTransitions && failed(replanSupersteps())) {
      return failure();
    }
    // A structural periodic candidate is only a cheap pipeline-shaping hint.
    // Keep Auto through coroutine lowering, where physical aliases, exact
    // fanout, and direct-fragment coverage can be proved together. A false
    // positive must remain eligible for the generic/AOT fallback.
  }
  bool pruneModel = options.target == TargetKind::Native &&
                    options.kind == NativeOutputKind::Executable &&
                    options.optLevel > 0;
  bool keepPrivateReadDefinitions =
      pruneModel && native::has<native::ReadableEvalState>(module);
  if (pruneModel)
    native::mark<native::ClosedExecutable>(module);
  else
    native::remove<native::ClosedExecutable>(module);
  if (failed(lowerToLLVM(module, *targetMachine, backend->getTriple(),
                         useBytecode, options.vpi, options.bytecodeScope,
                         *nativeScheduler, options.nativeRank, options.optLevel,
                         backend->supportsSemanticPartitions() && !useBytecode,
                         options.timing, options.verifyEach, options.irDump,
                         options.passFailure)))
    return failure();
  auto lastBackendTiming = std::chrono::steady_clock::now();
  auto markBackendTiming = [&](StringRef name) {
    if (!options.timing)
      return;
    auto now = std::chrono::steady_clock::now();
    double seconds =
        std::chrono::duration<double>(now - lastBackendTiming).count();
    errs() << "talos backend timing: " << name << ": " << seconds << " s\n";
    lastBackendTiming = now;
  };

  std::optional<NativePartitionPlan> nativePartitionPlan;
  if (backend->supportsSemanticPartitions() && !useBytecode &&
      options.kind == NativeOutputKind::Executable) {
    FailureOr<std::optional<NativePartitionPlan>> plan =
        readNativePartitionPlan(module);
    if (failed(plan))
      return failure();
    nativePartitionPlan = std::move(*plan);
  }
  auto prunePartitionInventory = [&](const llvm::StringSet<> &removed) {
    if (nativePartitionPlan)
      for (NativePartition &partition : nativePartitionPlan->partitions) {
        llvm::erase_if(partition.members, [&](const std::string &name) {
          return removed.contains(name);
        });
        llvm::erase_if(partition.exports, [&](const std::string &name) {
          return removed.contains(name);
        });
      }
  };

  registerLLVMDialectTranslation(*module.getContext());
  registerBuiltinDialectTranslation(*module.getContext());
  llvm::StringSet<> nativeExports;
  for (LLVM::LLVMFuncOp function : module.getOps<LLVM::LLVMFuncOp>()) {
    if (dpi::has<dpi::Export>(function))
      nativeExports.insert(function.getSymName());
  }
  if (pruneModel) {
    // The manifest is an ownership inventory, not a set of live entry points.
    // It has been read above; retain only surviving members in the C++ plan.
    native::remove<native::PhysicalPartitionManifest>(module);
    auto removed = detail::pruneNativeExecutableSymbols(module, nativeExports,
                                                        options.verifyEach);
    if (failed(removed))
      return failure();
    prunePartitionInventory(*removed);
    if (options.timing) {
      errs() << "talos native pruning: MLIR symbols removed=" << removed->size()
             << '\n';
      detail::reportNativePrunedSymbols(*removed, "MLIR");
    }
    markBackendTiming("MLIR symbol dead-code elimination");
  }
  if (failed(materializeDeferredRuntimeByteGlobals(module)))
    return failure();
  markBackendTiming("runtime byte-global materialization");
  if (pruneModel) {
    unsigned changed = detail::balanceNativeGlobalInitializers(
        module, targetMachine->createDataLayout());
    if (options.timing)
      errs() << "talos native balanced global initializers: " << changed
             << '\n';
    markBackendTiming("global initializer balancing");
  }
  if (failed(addressNativeStateThroughBases(module)))
    return failure();
  SmallVector<std::string> startupModules;
  for (const SharedLibraryInput &input : options.sharedLibraryInputs)
    if (input.hasVPIStartup)
      startupModules.push_back(input.loaderName);
  if (failed(lowerNativeStartupLifecycle(module, startupModules)))
    return failure();
  markBackendTiming("startup lifecycle lowering");
  auto llvmContext = std::make_unique<llvm::LLVMContext>();
  std::unique_ptr<llvm::Module> llvmModule =
      translateModuleToLLVMIR(module, *llvmContext, "talos");
  if (!llvmModule) {
    errs() << "talos: error: LLVM dialect translation failed\n";
    return failure();
  }
  markBackendTiming("MLIR to LLVM translation");
  // Translation has fully consumed the lowered MLIR. Release its operation
  // storage before building LLVM partitions or entering LTO; otherwise large
  // designs retain both complete IR representations through the peak-memory
  // backend phase. Nothing below reads the module body, so an idle MLIR
  // worker can destroy it while this thread prepares the LLVM module.
  std::shared_future<void> mlirTeardown;
  auto releaseMLIR = [&module] {
    module.getBody()->clear();
    releaseFreedHeapPages();
  };
  if (module.getContext()->isMultithreadingEnabled())
    mlirTeardown =
        module.getContext()->getThreadPool().async(std::move(releaseMLIR));
  else
    releaseMLIR();
  auto waitForMLIRTeardown = llvm::scope_exit([&] {
    if (mlirTeardown.valid())
      mlirTeardown.wait();
  });
  llvmModule->setTargetTriple(Triple(backend->getTriple()));
  llvmModule->setDataLayout(targetMachine->createDataLayout());
  if (options.target == TargetKind::Native) {
    applyNativeFunctionTargetAttributes(*llvmModule, *targetMachine);
    markGeneratedFunctionsNoUnwind(*llvmModule);
  }
  markBackendTiming("native function attributes");
  if (options.debugNativeExecutionCounts &&
      !detail::addNativeExecutionCounts(*llvmModule)) {
    errs() << "talos: error: execution counts require a generated main\n";
    return failure();
  }
  if (pruneModel) {
    // Partitioning promotes implementation-local definitions to external
    // linkage for cross-object references. Eliminate unreachable model code
    // first, while the complete reference graph is available, rather than
    // optimizing and code-generating bodies the final linker will discard.
    llvm::StringSet<> removed =
        detail::pruneNativeExecutableModel(*llvmModule, nativeExports);
    prunePartitionInventory(removed);
    if (options.timing) {
      errs() << "talos native pruning: LLVM symbols removed=" << removed.size()
             << '\n';
      detail::reportNativePrunedSymbols(removed, "LLVM");
    }
    markBackendTiming("generated model dead-code elimination");
  }
  if (options.timing) {
    SmallVector<std::pair<uint64_t, StringRef>> functions;
    uint64_t instructions = 0;
    for (const llvm::Function &function : *llvmModule) {
      if (function.isDeclaration())
        continue;
      uint64_t count = function.getInstructionCount();
      instructions += count;
      functions.emplace_back(count, function.getName());
    }
    llvm::sort(functions, [](const auto &lhs, const auto &rhs) {
      return lhs.first != rhs.first ? lhs.first > rhs.first
                                    : lhs.second < rhs.second;
    });
    errs() << "talos native LLVM inventory: functions=" << functions.size()
           << " instructions=" << instructions << '\n';
    for (const auto &[count, name] : llvm::ArrayRef(functions).take_front(
             std::min<size_t>(10, functions.size())))
      errs() << "talos native LLVM body: instructions=" << count
             << " name=" << name << '\n';
  }
  bool splitModule = nativePartitionPlan &&
                     shouldSplitNativeModule(*llvmModule, *nativePartitionPlan);
  bool thinLTO = splitModule && options.optLevel != 0 && !options.noLTO;
  std::optional<NativeModuleSplitPlan> splitPlan;
  if (splitModule) {
    auto plan = planNativeModuleSplit(*llvmModule, *nativePartitionPlan,
                                      keepPrivateReadDefinitions,
                                      hostOptLevel != 0, thinLTO);
    if (!plan) {
      logAllUnhandledErrors(plan.takeError(), errs(), "talos: error: ");
      return failure();
    }
    splitPlan = std::move(*plan);
    if (options.timing)
      errs() << "talos backend timing: helpers with private copies: "
             << splitPlan->replicated.size() << '\n';
  }
  if (failed(inlineLiveTerminationQueries(*llvmModule)))
    return failure();
  if (!splitModule &&
      failed(optimizeLLVMModule(*llvmModule, *targetMachine, hostOptLevel)))
    return failure();

  bool fullLTO = options.kind == NativeOutputKind::Executable && !useBytecode &&
                 !options.noLTO && backend->usesFullLTO(options.optLevel) &&
                 !thinLTO;
  if (fullLTO) {
    // LLD's explicit --lto=full mode selects LLVM's unified LTO pipeline.
    // Match Clang -flto=full -funified-lto bitcode so every module in the
    // optimized link carries the required pipeline marker.
    llvmModule->addModuleFlag(llvm::Module::Error, "EnableSplitLTOUnit", 1);
    llvmModule->addModuleFlag(llvm::Module::Error, "UnifiedLTO", 1);
  }

  if (options.kind == NativeOutputKind::LLVMIR) {
    std::error_code error;
    raw_fd_ostream output(options.outputPath, error, sys::fs::OF_Text);
    if (error) {
      errs() << "talos: error: could not open LLVM IR output '"
             << options.outputPath << "': " << error.message() << '\n';
      return failure();
    }
    llvmModule->print(output, nullptr);
    output.flush();
    if (output.has_error()) {
      errs() << "talos: error: failed while writing LLVM IR output '"
             << options.outputPath << "': " << output.error().message() << '\n';
      output.clear_error();
      return failure();
    }
    return success();
  }

  SmallVector<SmallString<256>, 4> moduleTemporaries;
  SmallVector<std::string> modulePaths;
  auto removeTemporaries = [&] {
    for (const SmallString<256> &path : moduleTemporaries)
      sys::fs::remove(path);
  };
  if (splitModule) {
    if (thinLTO) {
      std::vector<std::string> partitionBitcode(splitPlan->groups.size());
      std::vector<double> partitionPreLinkSeconds(splitPlan->groups.size(),
                                                  0.0);
      std::vector<std::string> partitionOutputPaths(splitPlan->groups.size());
      std::vector<std::unique_ptr<TargetMachine>> partitionTargets;
      partitionTargets.reserve(splitPlan->groups.size());
      std::vector<std::unique_ptr<llvm::Module>> takenPartitions;
      takenPartitions.reserve(splitPlan->groups.size());
      for (auto [index, group] : llvm::enumerate(splitPlan->groups)) {
        std::unique_ptr<llvm::Module> partition =
            takeNativeModulePartition(*llvmModule, *splitPlan, group);
        bool nativeObject = splitPlan->nativeObjectGroups.contains(group);
        if (!nativeObject) {
          partition->addModuleFlag(llvm::Module::Error, "EnableSplitLTOUnit",
                                   1);
          partition->addModuleFlag(llvm::Module::Error, "UnifiedLTO", 1);
        }
        SmallVector<char, 0> storage;
        raw_svector_ostream stream(storage);
        WriteBitcodeToFile(*partition, stream);
        partitionBitcode[index].assign(storage.begin(), storage.end());
        // ThinLTO imports source modules in lexical filename order. Put the
        // stable partition index before the random temporary suffix so that
        // fresh builds retain the same import and global definition order.
        FailureOr<SmallString<256>> temporary = makeTemporaryBeside(
            (Twine(options.outputPath) + ".part-" + Twine(index)).str(),
            nativeObject ? ".o" : ".bc");
        if (failed(temporary)) {
          errs() << "talos: error: could not create ThinLTO partition "
                    "temporary\n";
          llvmModule->dropAllReferences();
          removeTemporaries();
          return failure();
        }
        moduleTemporaries.push_back(std::move(*temporary));
        partitionOutputPaths[index] = moduleTemporaries.back().str().str();
        std::string error;
        std::unique_ptr<TargetMachine> workerTarget =
            backend->createTargetMachine(error, hostOptLevel);
        if (!workerTarget) {
          errs() << "talos: error: could not create ThinLTO pre-link "
                    "target: "
                 << error << '\n';
          llvmModule->dropAllReferences();
          removeTemporaries();
          return failure();
        }
        partitionTargets.push_back(std::move(workerTarget));
        takenPartitions.push_back(std::move(partition));
      }
      takenPartitions.clear();
      llvmModule.reset();
      releaseFreedHeapPages();
      markBackendTiming("partition serialization and ThinLTO target creation");

      ThreadPoolStrategy strategy =
          hardware_concurrency(std::max<uint32_t>(1, options.compileThreads));
      strategy.Limit = true;
      DefaultThreadPool pool(strategy);
      std::vector<std::shared_future<bool>> futures;
      futures.reserve(partitionBitcode.size());
      std::mutex diagnosticMutex;
      for (size_t index = 0; index != partitionBitcode.size(); ++index)
        futures.push_back(pool.async([&, index] {
          auto workerStart = std::chrono::steady_clock::now();
          llvm::LLVMContext workerContext;
          MemoryBufferRef buffer(partitionBitcode[index],
                                 partitionOutputPaths[index]);
          Expected<std::unique_ptr<llvm::Module>> parsed =
              parseBitcodeFile(buffer, workerContext);
          if (!parsed) {
            std::lock_guard<std::mutex> lock(diagnosticMutex);
            logAllUnhandledErrors(parsed.takeError(), errs(),
                                  "talos: error: ThinLTO partition parse "
                                  "failed: ");
            return false;
          }
          // Legalize coroutine state machines before either emitting the
          // ThinLTO summary or compiling an isolated oversized definition.
          // Ordinary shards receive their sole O3/IPO pipeline from LLD;
          // direct shards receive the same local O3 pipeline here once.
          if (failed(lowerLLVMCoroutines(**parsed, *partitionTargets[index],
                                         hostOptLevel != 0)))
            return false;
          bool nativeObject =
              splitPlan->nativeObjectGroups.contains(splitPlan->groups[index]);
          if (nativeObject &&
              failed(optimizeLLVMModule(**parsed, *partitionTargets[index],
                                        hostOptLevel)))
            return false;
          LogicalResult wrotePartition =
              nativeObject
                  ? writeObject(**parsed, *partitionTargets[index],
                                partitionOutputPaths[index],
                                backend->getDescription())
                  : writeBitcode(**parsed, partitionOutputPaths[index]);
          if (failed(wrotePartition)) {
            return false;
          }
          partitionPreLinkSeconds[index] =
              std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                            workerStart)
                  .count();
          return true;
        }));
      pool.wait();
      for (const std::shared_future<bool> &future : futures)
        if (!future.get()) {
          removeTemporaries();
          return failure();
        }
      modulePaths.clear();
      llvm::append_range(modulePaths, partitionOutputPaths);
      if (options.timing)
        for (auto [index, seconds] : llvm::enumerate(partitionPreLinkSeconds))
          errs() << "talos backend timing: partition " << index
                 << " coroutine legalization and "
                 << (splitPlan->nativeObjectGroups.contains(
                         splitPlan->groups[index])
                         ? "direct O3 object"
                         : "ThinLTO bitcode")
                 << ": " << seconds << " s\n";
      markBackendTiming("parallel coroutine legalization and shard emission");
    } else {
      // A taken partition retains the source LLVMContext. Take and serialize
      // one partition at a time on this thread, then parse each into a private
      // context so optimization and codegen are safe to run concurrently.
      // With multiple threads start each partition as soon as it is
      // serialized, heaviest first, to overlap the remaining work.
      bool serial = options.compileThreads == 1;
      size_t partitionCount = splitPlan->groups.size();
      std::vector<std::string> partitionBitcode(partitionCount);
      std::vector<double> partitionCodegenSeconds(partitionCount, 0.0);
      std::vector<double> partitionParseSeconds(partitionCount, 0.0);
      std::vector<double> partitionOptimizationSeconds(partitionCount, 0.0);
      std::vector<double> partitionObjectSeconds(partitionCount, 0.0);
      double bitcodeSerializationSeconds = 0.0;
      std::vector<std::unique_ptr<TargetMachine>> partitionTargets(
          partitionCount);
      modulePaths.resize(partitionCount);
      // Bodies not yet taken still use the definitions of earlier partitions,
      // so keep them together until none remains to be taken; the producer
      // can then release their shared source IR.
      std::vector<std::unique_ptr<llvm::Module>> serializedPartitions;
      double takeSeconds = 0.0;
      SmallVector<size_t> takeOrder(partitionCount);
      std::iota(takeOrder.begin(), takeOrder.end(), size_t{0});
      llvm::stable_sort(takeOrder, [&](size_t lhs, size_t rhs) {
        return splitPlan->weights.lookup(splitPlan->groups[lhs]) >
               splitPlan->weights.lookup(splitPlan->groups[rhs]);
      });
      std::mutex diagnosticMutex;
      std::vector<std::shared_future<bool>> futures;
      futures.reserve(partitionCount);
      ThreadPoolStrategy strategy =
          hardware_concurrency(std::max<uint32_t>(1, options.compileThreads));
      strategy.Limit = true;
      DefaultThreadPool pool(strategy);
      auto compilePartition = [&](size_t index) {
        auto workerStart = std::chrono::steady_clock::now();
        llvm::LLVMContext workerContext;
        MemoryBufferRef buffer(partitionBitcode[index], modulePaths[index]);
        Expected<std::unique_ptr<llvm::Module>> parsed =
            parseBitcodeFile(buffer, workerContext);
        if (!parsed) {
          std::lock_guard<std::mutex> lock(diagnosticMutex);
          logAllUnhandledErrors(parsed.takeError(), errs(),
                                "talos: error: partition parse failed: ");
          return false;
        }
        auto optimizationStart = std::chrono::steady_clock::now();
        partitionParseSeconds[index] =
            std::chrono::duration<double>(optimizationStart - workerStart)
                .count();
        if (failed(optimizeLLVMModule(**parsed, *partitionTargets[index],
                                      hostOptLevel)))
          return false;
        auto objectStart = std::chrono::steady_clock::now();
        partitionOptimizationSeconds[index] =
            std::chrono::duration<double>(objectStart - optimizationStart)
                .count();
        if (failed(writeObject(**parsed, *partitionTargets[index],
                               modulePaths[index], backend->getDescription())))
          return false;
        partitionTargets[index].reset();
        auto workerEnd = std::chrono::steady_clock::now();
        partitionObjectSeconds[index] =
            std::chrono::duration<double>(workerEnd - objectStart).count();
        partitionCodegenSeconds[index] =
            std::chrono::duration<double>(workerEnd - workerStart).count();
        return true;
      };
      auto abandonPartitions = [&] {
        pool.wait();
        llvmModule->dropAllReferences();
        removeTemporaries();
      };
      for (size_t index : takeOrder) {
        unsigned group = splitPlan->groups[index];
        auto takeStart = std::chrono::steady_clock::now();
        std::unique_ptr<llvm::Module> partition =
            takeNativeModulePartition(*llvmModule, *splitPlan, group);
        SmallVector<char, 0> storage;
        raw_svector_ostream stream(storage);
        auto serializationStart = std::chrono::steady_clock::now();
        takeSeconds +=
            std::chrono::duration<double>(serializationStart - takeStart)
                .count();
        WriteBitcodeToFile(*partition, stream);
        bitcodeSerializationSeconds +=
            std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                          serializationStart)
                .count();
        partitionBitcode[index].assign(storage.begin(), storage.end());
        serializedPartitions.push_back(std::move(partition));
        FailureOr<SmallString<256>> temporary = makeTemporaryBeside(
            (Twine(options.outputPath) + ".part-" + Twine(index)).str(), ".o");
        if (failed(temporary)) {
          errs() << "talos: error: could not create partition temporary\n";
          abandonPartitions();
          return failure();
        }
        moduleTemporaries.push_back(std::move(*temporary));
        modulePaths[index] = moduleTemporaries.back().str().str();
        std::string error;
        partitionTargets[index] =
            backend->createTargetMachine(error, hostOptLevel);
        if (!partitionTargets[index]) {
          errs() << "talos: error: could not create partition target: " << error
                 << '\n';
          abandonPartitions();
          return failure();
        }
        if (!serial)
          futures.push_back(pool.async(
              [&compilePartition, index] { return compilePartition(index); }));
      }
      {
        // Workers report failures on the same stream.
        std::lock_guard<std::mutex> lock(diagnosticMutex);
        if (options.timing) {
          errs() << "talos backend timing: partition extraction: " << takeSeconds
                 << " s\n";
          errs() << "talos backend timing: partition bitcode serialization: "
                 << bitcodeSerializationSeconds << " s\n";
        }
        markBackendTiming("partition serialization and target creation");
      }

      // Workers only read serialized bitcode into private contexts. Release
      // the source IR here, after every partition has been serialized. A pool
      // task queued behind the compilation jobs retains that entire IR until
      // most workers finish, overlapping it with peak code-generation memory.
      serializedPartitions.clear();
      llvmModule.reset();
      llvmContext.reset();
      releaseFreedHeapPages();
      // With one compiler thread, reuse the producer's freed heap for
      // codegen. A separate worker arena can retain its peak until link.
      if (serial)
        for (size_t index : takeOrder)
          if (!compilePartition(index)) {
            removeTemporaries();
            return failure();
          }
      pool.wait();
      for (const std::shared_future<bool> &future : futures)
        if (!future.get()) {
          removeTemporaries();
          return failure();
        }
      if (options.timing)
        for (auto [index, seconds] : llvm::enumerate(partitionCodegenSeconds)) {
          errs() << "talos backend timing: partition " << index
                 << " optimization and codegen: " << seconds << " s\n";
          errs() << "talos backend timing: partition " << index
                 << " bitcode parsing: " << partitionParseSeconds[index]
                 << " s\n";
          errs() << "talos backend timing: partition " << index
                 << " LLVM optimization: "
                 << partitionOptimizationSeconds[index] << " s\n";
          errs() << "talos backend timing: partition " << index
                 << " object emission: " << partitionObjectSeconds[index]
                 << " s\n";
        }
      markBackendTiming(serial ? "serial partition optimization and codegen"
                               : "parallel partition optimization and codegen");
    }
  } else {
    FailureOr<SmallString<256>> moduleTemporary =
        makeTemporaryBeside(options.outputPath, fullLTO ? ".bc" : ".o");
    if (failed(moduleTemporary)) {
      errs() << "talos: error: could not create temporary target module\n";
      return failure();
    }
    moduleTemporaries.push_back(std::move(*moduleTemporary));
    LogicalResult wroteModule =
        fullLTO
            ? writeBitcode(*llvmModule, moduleTemporaries.back())
            : writeObject(*llvmModule, *targetMachine, moduleTemporaries.back(),
                          backend->getDescription());
    if (failed(wroteModule)) {
      removeTemporaries();
      return failure();
    }
    modulePaths.push_back(moduleTemporaries.back().str().str());
  }
  if (options.kind == NativeOutputKind::Object) {
    if (moduleTemporaries.size() != 1 ||
        failed(
            atomicallyReplace(moduleTemporaries.front(), options.outputPath))) {
      removeTemporaries();
      return failure();
    }
    return success();
  }

  // Linking consumes only the emitted object/bitcode files. Release the
  // partition inventory and target's codegen tables along with the IR
  // before in-process LLD allocates its own input graph and worker stacks.
  splitPlan.reset();
  nativePartitionPlan.reset();
  llvmModule.reset();
  targetMachine.reset();
  llvmContext.reset();
  releaseFreedHeapPages();

  std::optional<std::string> support =
      backend->findSupportTree(options.executablePath);
  if (!support) {
    errs() << "talos: error: " << backend->getDescription()
           << " link support tree was not found relative to '"
           << options.executablePath << "'\n";
    removeTemporaries();
    return failure();
  }
  LogicalResult linked = backend->linkExecutable(
      modulePaths, options.outputPath, *support, options, thinLTO);
  markBackendTiming("native link");
  removeTemporaries();
  return linked;
}

} // namespace talos::driver
