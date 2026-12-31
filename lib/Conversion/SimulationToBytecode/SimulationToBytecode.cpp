//===- SimulationToBytecode.cpp - Strict design-wide bytecode encoder -----===//

#include "talos/Conversion/SimulationToBytecode.h"
#include "talos/Conversion/FunctionalCoverageSchemaVerification.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

#include "talos/Analysis/ClassBitstreamPlan.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/NativeStorageLayout.h"

#include "BytecodeEncoder.h"
#include "BytecodeSerialization.h"
#include "talos/Analysis/NativeStateLayoutAnalysis.h"
#include "talos/Analysis/NetConnectivityAnalysis.h"
#include "talos/Analysis/PostponedChangeAnalysis.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/SimulationProcessFrameAnalysis.h"
#include "talos/Analysis/SimulationVPIAnalysis.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"
#include "talos/Analysis/SSAValueAnalysis.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/ADT/SparseBitVector.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/xxhash.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_ENCODETALOSSIMTOBYTECODEPASS
#include "talos/Conversion/Passes.h.inc"

namespace bytecode {
namespace {

constexpr uint32_t kExecutionHasBytecode = TALOS_RT_EXECUTION_HAS_BYTECODE;
constexpr uint32_t kExecutionHasDatabase =
    TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE;
constexpr uint32_t kExecutionVPIRead = TALOS_RT_EXECUTION_VPI_READ;
constexpr uint32_t kExecutionVPIWrite = TALOS_RT_EXECUTION_VPI_WRITE;
constexpr uint32_t kExecutionRequireBytecode =
    TALOS_RT_EXECUTION_REQUIRE_BYTECODE;
constexpr uint32_t kExecutionPreponedSnapshot =
    TALOS_RT_EXECUTION_PREPONED_SNAPSHOT;
constexpr uint32_t kExecutionWaveformMetadata =
    TALOS_RT_EXECUTION_WAVEFORM_METADATA;
constexpr uint32_t kDatabaseProfileRead = TALOS_RT_DESIGN_PROFILE_READ;
constexpr uint32_t kDatabaseProfileWrite = TALOS_RT_DESIGN_PROFILE_WRITE;

} // namespace

static bool needsWaveformMetadata(sim::SimDesignOp design) {
  bool needed = false;
  design.walk([&](Operation *operation) {
    if (isa<sim::SimDumpOpenOp, sim::SimDumpOpenStringOp,
            sim::SimDumpTimescaleOp, sim::SimDumpVarsOp, sim::SimDumpAllOp,
            sim::SimDumpControlOp, sim::SimDumpLimitOp, sim::SimDumpFlushOp,
            sim::SimDumpPortsOp, sim::SimDumpPortsControlOp>(operation))
      needed = true;
  });
  return needed;
}

struct SampledAccess {
  schedule::ComputeResourceKind resource;
  uint64_t descriptor, low, width, rootWidth;
};

static FailureOr<SmallVector<SampledAccess>>
collectSampledAccesses(sim::SimDesignOp design) {
  SmallVector<SampledAccess> accesses;
  bool invalidSampledRange = false;
  std::optional<analysis::HandleDataflowAnalysis> provenanceAnalysis;
  std::optional<llvm::DenseSet<uint64_t>> staticManagedStorages;
  auto managedKindMask = [](Type type) -> uint32_t {
    SmallVector<sim::ManagedHandleSlot> slots;
    if (!sim::getManagedHandleSlots(type, slots))
      return 0;
    uint32_t mask = 0;
    for (const auto &slot : slots)
      mask |= slot.kindMask;
    return mask;
  };
  sim::forEachDesignOp(design, [&](sim::SimFuncOp function) {
    std::optional<analysis::HandleFacts> provenance;
    function.walk([&](Operation *sampled) {
      Value source;
      Type resultType;
      if (auto read = dyn_cast<sim::SimSampledReadOp>(sampled)) {
        source = read.getSource();
        resultType = read.getResult().getType();
      } else if (auto report = dyn_cast<sim::SimMonitorReadOp>(sampled)) {
        // The initial comparison reads the Preponed image of the reported
        // range. A conditional or interface access can report the whole
        // signal even when the expression samples one bit (16.5.1, 21.2.3).
        source = report.getSource();
        if (report.getKind() != sim::MonitorReadKind::Sampled || !source ||
            source.getType().isSignlessInteger(64))
          return;
        auto ref = dyn_cast<sim::RefType>(source.getType());
        resultType =
            ref ? ref.getElementType()
                : cast<sim::NetType>(source.getType()).getElementType();
      } else {
        return;
      }
      // Sampling is opt-in. Derive value provenance only for a body that
      // actually samples, and share the immutable driver-to-net index across
      // those bodies. Unsampled designs must not pay a design scan per actor.
      if (!provenance) {
        if (!provenanceAnalysis)
          provenanceAnalysis.emplace(design);
        provenance.emplace(provenanceAnalysis->derive(function));
      }
      auto found = provenance->find(source);
      std::optional<unsigned> width = sim::getSampledValueWidth(resultType);
      if (uint32_t mask = managedKindMask(resultType)) {
        if (!staticManagedStorages) {
          staticManagedStorages.emplace();
          // The scheduler registers every sampled managed slot as a GC root
          // (and snapshots container values on change), including those of
          // arrays and structures.
          for (auto decl : design.getOps<sim::SimStorageDeclOp>())
            if (decl.getLifetime() != sim::Lifetime::Automatic &&
                managedKindMask(decl.getType()) != 0)
              staticManagedStorages->insert(decl.getId());
        }
        if (found == provenance->end() || !found->second.descriptor ||
            found->second.resource != schedule::ComputeResourceKind::Storage ||
            !staticManagedStorages->contains(*found->second.descriptor)) {
          sampled->emitOpError(mask == TALOS_RT_MANAGED_ROOT_KIND_STRING
                                   ? "sampled strings require static storage"
                                   : "sampled managed values require static "
                                     "storage");
          invalidSampledRange = true;
          return;
        }
      }
      if (found == provenance->end() || !found->second.descriptor || !width) {
        sampled->emitOpError("requires a proven canonical descriptor and a "
                             "fixed-width sampled result");
        invalidSampledRange = true;
        return;
      }
      // A dynamic selection retains its descriptor identity, but its selected
      // address is not known until execution. Preserve that object's complete
      // Preponed range once, then let the sampled handle select within it.
      // This neither clones a read for every lane nor substitutes current
      // state for the sampled array (IEEE 1800-2023 16.5.1). Unknown roots
      // remain rejected above; unsampled objects require no snapshot.
      uint64_t low = found->second.dynamic ? 0 : found->second.low;
      // A CFG join may select among static subranges of one descriptor.
      // Provenance contains their union, not just the loaded result's width.
      uint64_t rangeWidth =
          found->second.dynamic ? found->second.rootWidth : found->second.width;
      if (rangeWidth == 0 || *width > rangeWidth) {
        sampled->emitOpError("has no bounded canonical sampled range");
        invalidSampledRange = true;
        return;
      }
      auto resource = found->second.resource;
      if (resource != schedule::ComputeResourceKind::Storage &&
          resource != schedule::ComputeResourceKind::Net) {
        sampled->emitOpError("references an unknown canonical state object");
        invalidSampledRange = true;
        return;
      }
      accesses.push_back({resource, *found->second.descriptor, low, rangeWidth,
                          found->second.rootWidth});
    });
  });
  if (invalidSampledRange)
    return failure();
  return accesses;
}

// Freeze the placement before encoding addresses for either execution tier.
// Descriptor identities and the semantic sample ranges remain independent
// of how canonical storage is arranged (1800-2023 4.4.2.1, 16.5.1).
static void freezeSampledPlacement(sim::SimDesignOp design,
                                   ArrayRef<SampledAccess> accesses) {
  auto module = design->getParentOfType<ModuleOp>();
  // An existing execution image already assigns the canonical offsets.
  if (accesses.empty() || native::has<native::SampledPlacement>(module) ||
      runtime::has<runtime::StateBits>(module))
    return;
  using Resource = schedule::ComputeResourceKind;
  using Key = std::pair<Resource, uint64_t>;
  DenseSet<Key> whole;
  for (const auto &access : accesses)
    if (!access.low && access.width == access.rootWidth && access.width <= 64)
      whole.insert({access.resource, access.descriptor});
  if (whole.size() < 2)
    return;
  struct Root {
    unsigned bytes, width;
    Resource resource;
    uint64_t descriptor;
  };
  SmallVector<Root> roots;
  size_t bytes = 0;
  auto consider = [&](Resource resource, uint64_t id, Type type) {
    if (!whole.contains({resource, id}))
      return;
    unsigned container = analysis::getSampledContainerBytes(type);
    if (container) {
      roots.push_back({container, *analysis::getSimulationStorageBitWidth(type),
                       resource, id});
      bytes += container;
    }
  };
  for (auto decl : design.getOps<sim::SimStorageDeclOp>())
    consider(Resource::Storage, decl.getId(), decl.getType());
  for (auto decl : design.getOps<sim::SimNetDeclOp>())
    consider(Resource::Net, decl.getId(), decl.getType());
  // Keep small layouts intact when they do not fill even one native vector.
  if (roots.size() < 2 || bytes < 16)
    return;
  llvm::sort(roots, [](const Root &a, const Root &b) {
    if (a.bytes != b.bytes)
      return a.bytes > b.bytes;
    return std::tie(a.width, a.resource, a.descriptor) <
           std::tie(b.width, b.resource, b.descriptor);
  });
  SmallVector<int64_t> pairs;
  for (const Root &root : roots) {
    pairs.push_back(static_cast<int64_t>(root.resource));
    pairs.push_back(static_cast<int64_t>(root.descriptor));
  }
  native::set<native::SampledPlacement>(
      module, DenseI64ArrayAttr::get(design.getContext(), pairs));
}

static FailureOr<SmallVector<SimulationSampledRange>>
planSampledRanges(sim::SimDesignOp design, const StateLayout &state,
                  ArrayRef<SampledAccess> accesses) {
  SmallVector<SimulationSampledRange> sampledRanges;
  for (const auto &access : accesses) {
    const auto &offsets =
        access.resource == schedule::ComputeResourceKind::Storage
            ? state.storageOffsets
            : state.netOffsets;
    auto base = offsets.find(access.descriptor);
    if (base == offsets.end() || base->second > state.bits ||
        access.low > state.bits - base->second ||
        access.width > state.bits - base->second - access.low)
      return design.emitOpError("canonical sampled range exceeds design state"),
             failure();
    sampledRanges.push_back({base->second + access.low, access.width});
  }
  llvm::sort(sampledRanges, [](const SimulationSampledRange &lhs,
                               const SimulationSampledRange &rhs) {
    return std::tie(lhs.bitOffset, lhs.bitWidth) <
           std::tie(rhs.bitOffset, rhs.bitWidth);
  });
  SmallVector<SimulationSampledRange> coalescedRanges;
  for (const SimulationSampledRange &range : sampledRanges) {
    if (coalescedRanges.empty() ||
        range.bitOffset > coalescedRanges.back().bitOffset +
                              coalescedRanges.back().bitWidth) {
      coalescedRanges.push_back(range);
      continue;
    }
    uint64_t end = range.bitOffset + range.bitWidth;
    uint64_t &width = coalescedRanges.back().bitWidth;
    width = std::max(width, end - coalescedRanges.back().bitOffset);
  }
  return coalescedRanges;
}

Encoder::Encoder(sim::SimDesignOp design,
                 const SimulationBytecodeOptions &options,
                 const llvm::DataLayout &dataLayout)
    : design(design), options(options), dataLayout(dataLayout) {}

FailureOr<EncodedSimulationDesign> Encoder::encode() {
  if (failed(analysis::verifyNativeStorageLayouts(design, dataLayout)))
    return failure();
  ModuleOp module = design->getParentOfType<ModuleOp>();
  bool hasClassBitstreamSource =
      module && sim::has<sim::metadata::ClassBitstreamSource>(module);
  if (hasClassBitstreamSource &&
      failed(analysis::materializeClassBitstreamPlan(design, dataLayout)))
    return failure();
  bool hasClassBitstream =
      module && runtime::has<runtime::ClassBitstreamBlob>(module);
  vpiProfile = getVPIProfile();
  retainContinuousHistory =
      analysis::needsContinuousContributionHistory(design);
  if (vpiProfile == UINT32_MAX)
    return failure();
  if (failed(prepareClassLayouts()))
    return failure();
  if (failed(prepareStaticSpecializationSites()))
    return failure();
  FailureOr<sim::VPIGateSiteTable> gateSites =
      sim::buildVPIGateSiteTable(design);
  if (failed(gateSites))
    return failure();
  vpiGateSiteOfDrive = std::move(gateSites->siteOfDrive);
  auto sampleUses = collectSampledAccesses(design);
  if (failed(sampleUses))
    return failure();
  freezeSampledPlacement(design, *sampleUses);
  FailureOr<StateLayout> builtState = buildStateLayout(design);
  if (failed(builtState))
    return failure();
  state = *builtState;
  FailureOr<SmallVector<SimulationSampledRange>> sampledRanges =
      planSampledRanges(design, state, *sampleUses);
  if (failed(sampledRanges))
    return failure();
  if (failed(planTwoStateRegisters()))
    return failure();
  // IEEE 1800-2023 38.36.1 (build/lrm-2023.txt:74040) requires a callback
  // after each change. A subscriber selects the retained source writer,
  // including ordered NBA publications (4.6, build/lrm-2023.txt:3826).
  // Full VPI already retains guarded state and source dependencies for writes
  // (38.34, build/lrm-2023.txt:73564). ReadableEvalState supplies that proof
  // for read-only images. A closed link without a VPI application has no
  // callback to fence at each source publication.
  // A DPI export that only reads adds no writer. One whose writes are bounded
  // to known descriptors marks those targets so callbacks are refused only on
  // them while unrelated watches remain available (35.7, 38.36.1).
  llvm::DenseSet<uint64_t> exportWrittenStorage;
  llvm::DenseSet<uint64_t> exportWrittenNets;
  const bool publishingWriters =
      (!options.requireBytecode || dpi::has<dpi::HasExports>(module)) &&
      !hasClassBitstream &&
      !native::has<native::NoVPIApplication>(module) &&
      ((vpiProfile & kDatabaseProfileWrite) ||
       (vpiProfile == TALOS_RT_DESIGN_PROFILE_READ &&
        (options.requireBytecode ||
         native::has<native::ReadableEvalState>(module)))) &&
      analysis::DPIEffectAnalysis::getExportUnwatchableWrites(
          design, exportWrittenStorage, exportWrittenNets);
  if (failed(planFunctions()))
    return failure();
  if (failed(planScheduleRanks()))
    return failure();
  if (failed(encodeFunctions()))
    return failure();
  if (hasClassBitstream && options.requireBytecode &&
      failed(analysis::bindClassBitstreamBytecodeSites(design)))
    return failure();
  EncodedSimulationDesign result;
  result.bytecode = serializeBytecode();
  if (result.bytecode.empty())
    return failure();
  uint32_t profile = vpiProfile;
  bool waveformMetadata = needsWaveformMetadata(design);
  uint32_t databaseProfile = profile;
  if (waveformMetadata)
    databaseProfile |= kDatabaseProfileRead;
  if (databaseProfile != 0) {
    llvm::DenseSet<uint64_t> noExportWrites;
    result.designDatabase = serializeDatabase(
        databaseProfile, profile != 0,
        publishingWriters ? exportWrittenStorage : noExportWrites,
        publishingWriters ? exportWrittenNets : noExportWrites);
    if (result.designDatabase.empty())
      return failure();
  }
  result.stateBitCount = state.bits;
  result.sampledRanges = std::move(*sampledRanges);
  result.requiresDynamicScanFeature = requiresDynamicScanFeature;
  result.requiresEventSnapshotFeature = requiresEventSnapshotFeature;
  result.requiresContainerBitstreamFeature = requiresContainerBitstreamFeature;
  result.requiresRecursiveBitstreamFeature = requiresRecursiveBitstreamFeature;
  result.executionFlags = kExecutionHasBytecode;
  if (native::has<native::TwoState>(design->getParentOfType<ModuleOp>()))
    result.executionFlags |= TALOS_RT_EXECUTION_TWO_STATE;
  if (design
          .walk([](Operation *operation) {
            return analysis::mayShowNetStrength(operation)
                       ? WalkResult::interrupt()
                       : WalkResult::advance();
          })
          .wasInterrupted())
    result.executionFlags |= TALOS_RT_EXECUTION_SHOWS_NET_STRENGTHS;
  if (!result.sampledRanges.empty())
    result.executionFlags |= kExecutionPreponedSnapshot;
  if (publishingWriters && nativeMethodCallees.empty() &&
      nativeTaskCallees.empty())
    result.executionFlags |= TALOS_RT_EXECUTION_VPI_PUBLISHING_WRITERS;
  if (options.requireBytecode)
    result.executionFlags |= kExecutionRequireBytecode;
  if (profile != 0) {
    result.executionFlags |= kExecutionHasDatabase | kExecutionVPIRead;
    if (profile & kDatabaseProfileWrite)
      result.executionFlags |= kExecutionVPIWrite;
  }
  if (waveformMetadata)
    result.executionFlags |= kExecutionHasDatabase | kExecutionWaveformMetadata;
  for (FunctionPlan &plan : plans)
    result.functions.push_back({plan.function.getSymName().str(), plan.index,
                                plan.scratchSize, plan.scratchAlignment,
                                plan.twoStateLogicRegisters,
                                nativeMethodCallees.contains(plan.index),
                                nativeTaskCallees.contains(plan.index)});
  return result;
}

uint32_t Encoder::reg(const FunctionPlan &plan, Value value) const {
  auto found = plan.registers.find(value);
  return found == plan.registers.end() ? kInvalidRegister : found->second;
}

uint32_t Encoder::temporary(FunctionPlan &plan, Type type) {
  FailureOr<Layout> layout = getLayout(type);
  if (failed(layout))
    return kInvalidRegister;
  layout->offset = llvm::alignTo(plan.scratchSize, uint64_t{8});
  plan.scratchSize = layout->offset + layout->size;
  plan.layouts.push_back(*layout);
  return plan.layouts.size() - 1;
}

uint32_t Encoder::temporaryLike(FunctionPlan &plan, Type type, Value model) {
  FailureOr<Layout> layout = getLayout(type);
  uint32_t modelRegister = reg(plan, model);
  if (failed(layout) || modelRegister == kInvalidRegister)
    return kInvalidRegister;
  if (isa<sim::LogicType>(type)) {
    layout->kind = plan.layouts[modelRegister].kind;
    layout->size = ((uint64_t{layout->width} + 63) / 64) *
                   (layout->kind == Logic ? 16 : 8);
    if (layout->kind == Bits)
      ++plan.twoStateLogicRegisters;
  }
  layout->offset = llvm::alignTo(plan.scratchSize, uint64_t{8});
  plan.scratchSize = layout->offset + layout->size;
  plan.layouts.push_back(*layout);
  return plan.layouts.size() - 1;
}

uint64_t Encoder::addConstant(const Layout &layout, const APInt &value,
                              const APInt *unknown) {
  uint64_t offset = constants.size();
  uint64_t limbs = (uint64_t{layout.width} + 63) / 64;
  auto appendPlane = [&](const APInt &plane) {
    for (uint64_t limb = 0; limb != limbs; ++limb) {
      unsigned bits = std::min<uint64_t>(64, layout.width - limb * 64);
      append64(constants, plane.extractBitsAsZExtValue(bits, limb * 64));
    }
  };
  appendPlane(value);
  if (layout.kind == Logic) {
    if (unknown)
      appendPlane(*unknown);
    else
      constants.resize(constants.size() + limbs * 8, 0);
  }
  return internConstant(offset);
}

uint64_t Encoder::addZeroConstant(const Layout &layout) {
  if (auto found = zeroConstants.find(layout.size);
      found != zeroConstants.end())
    return found->second;
  uint64_t offset = constants.size();
  constants.resize(constants.size() + layout.size, 0);
  offset = internConstant(offset);
  zeroConstants.try_emplace(layout.size, offset);
  return offset;
}

uint64_t Encoder::addRawConstant(ArrayRef<uint8_t> bytes) {
  uint64_t offset = constants.size();
  llvm::append_range(constants, bytes);
  return internConstant(offset);
}

uint64_t Encoder::addBytesConstant(ArrayRef<uint8_t> bytes) {
  uint64_t dataOffset = constants.size();
  llvm::append_range(constants, bytes);
  dataOffset = internConstant(dataOffset);
  uint64_t descriptorOffset = constants.size();
  append64(constants, dataOffset);
  append64(constants, bytes.size());
  return internConstant(descriptorOffset);
}

// Readers copy constants with unaligned loads, so any equal run serves.
uint64_t Encoder::internConstant(uint64_t first) {
  ArrayRef<uint8_t> run(constants.data() + first, constants.size() - first);
  if (run.empty())
    return first;
  auto &candidates = constantRuns[llvm::xxh3_64bits(run)];
  for (auto [start, size] : candidates)
    if (size == run.size() &&
        std::equal(run.begin(), run.end(), constants.begin() + start)) {
      constants.resize(first);
      return start;
    }
  candidates.push_back({first, run.size()});
  return first;
}

// An empty run is canonically 0, a valid start for a zero-length map.
uint32_t Encoder::internOperandRun(uint64_t first) {
  ArrayRef<OperandMap> run(operandMaps.data() + first,
                           operandMaps.size() - first);
  if (run.empty())
    return 0;
  ArrayRef<uint8_t> bytes(reinterpret_cast<const uint8_t *>(run.data()),
                          run.size() * sizeof(OperandMap));
  auto equal = [](const OperandMap &lhs, const OperandMap &rhs) {
    return lhs.destination == rhs.destination && lhs.source == rhs.source;
  };
  auto &candidates = operandRuns[llvm::xxh3_64bits(bytes)];
  for (auto [start, size] : candidates)
    if (size == run.size() && std::equal(run.begin(), run.end(),
                                         operandMaps.begin() + start, equal)) {
      operandMaps.resize(first);
      return static_cast<uint32_t>(start);
    }
  candidates.push_back({first, run.size()});
  return static_cast<uint32_t>(first);
}

uint32_t Encoder::addIntrinsicSite(const IntrinsicSite &site) {
  std::pair<uint64_t, uint64_t> key{
      (uint64_t{site.intrinsic} << 32) | site.firstOperand,
      (uint64_t{site.inputCount} << 32) | site.outputCount};
  auto [found, inserted] = siteIndices.try_emplace(
      key, static_cast<uint32_t>(intrinsicSites.size()));
  if (inserted)
    intrinsicSites.push_back(site);
  return found->second;
}

uint32_t Encoder::addIntrinsicSignature(uint32_t id, uint32_t inputCount,
                                        uint32_t outputCount, uint32_t flags) {
  std::pair<uint64_t, uint64_t> key{(static_cast<uint64_t>(id) << 32) | flags,
                                    (static_cast<uint64_t>(inputCount) << 32) |
                                        outputCount};
  auto found = intrinsicSignatureIndices.find(key);
  if (found != intrinsicSignatureIndices.end())
    return found->second;
  uint32_t index = intrinsicSignatures.size();
  intrinsicSignatures.push_back({id, inputCount, outputCount, flags});
  intrinsicSignatureIndices.try_emplace(key, index);
  return index;
}

LogicalResult Encoder::emitIntrinsicRegisters(FunctionPlan &plan, uint32_t id,
                                              ArrayRef<uint32_t> inputs,
                                              ArrayRef<uint32_t> outputs,
                                              uint32_t flags) {
  if (inputs.size() > UINT32_MAX || outputs.size() > UINT32_MAX ||
      operandMaps.size() > UINT32_MAX || intrinsicSites.size() > UINT32_MAX)
    return plan.function.emitOpError("bytecode intrinsic table is too large");
  uint32_t firstOperand = static_cast<uint32_t>(operandMaps.size());
  for (uint32_t input : inputs) {
    if (input == kInvalidRegister || input >= plan.layouts.size())
      return plan.function.emitOpError("bytecode intrinsic input is unmapped");
    operandMaps.push_back({0, input});
  }
  for (uint32_t output : outputs) {
    if (output == kInvalidRegister || output >= plan.layouts.size())
      return plan.function.emitOpError("bytecode intrinsic output is unmapped");
    operandMaps.push_back({output, 0});
  }
  firstOperand = internOperandRun(firstOperand);
  uint32_t signature =
      addIntrinsicSignature(id, static_cast<uint32_t>(inputs.size()),
                            static_cast<uint32_t>(outputs.size()), flags);
  IntrinsicSite record{signature, firstOperand,
                       static_cast<uint32_t>(inputs.size()),
                       static_cast<uint32_t>(outputs.size())};
  // A class bit-stream export is bound to its one (function, site) pair by
  // the class bit-stream plan, so its site stays unique (and a body holding
  // it is never shared).
  uint32_t site = static_cast<uint32_t>(intrinsicSites.size());
  if (id == kIntrinsicContainerExportBitstream)
    intrinsicSites.push_back(record);
  else
    site = addIntrinsicSite(record);
  emit({Intrinsic, 0, 0, 0, 0, 0, 0, site});
  return success();
}

LogicalResult Encoder::emitIntrinsic(FunctionPlan &plan, uint32_t id,
                                     ArrayRef<Value> inputs,
                                     ArrayRef<Value> outputs, uint32_t flags) {
  SmallVector<uint32_t> inputRegisters, outputRegisters;
  llvm::transform(inputs, std::back_inserter(inputRegisters),
                  [&](Value value) { return reg(plan, value); });
  llvm::transform(outputs, std::back_inserter(outputRegisters),
                  [&](Value value) { return reg(plan, value); });
  return emitIntrinsicRegisters(plan, id, inputRegisters, outputRegisters,
                                flags);
}

uint32_t Encoder::emitBytesConstant(FunctionPlan &plan,
                                    ArrayRef<uint8_t> bytes) {
  uint32_t result =
      temporary(plan, sim::BytesType::get(plan.function.getContext()));
  if (result != kInvalidRegister)
    emit({Constant, 0, result, 0, 0, 0, 0, addBytesConstant(bytes)});
  return result;
}

uint32_t Encoder::emitU64Constant(FunctionPlan &plan, uint64_t value) {
  Type i64 = IntegerType::get(plan.function.getContext(), 64);
  uint32_t result = temporary(plan, i64);
  if (result != kInvalidRegister)
    emit({Constant, 0, result, 0, 0, 0, 0,
          addConstant(plan.layouts[result], APInt(64, value))});
  return result;
}

template <typename Op>
uint32_t Encoder::emitOutputFormatMetadata(FunctionPlan &plan, Op op) {
  SmallVector<uint8_t> metadata;
  append32(metadata, 1);
  if constexpr (std::is_same_v<Op, sim::SimDisplayOp>)
    append32(metadata, op.getAppendNewline() ? 1 : 0);
  else
    append32(metadata, 0);
  append32(metadata, static_cast<uint32_t>(op.getDefaultRadix()));
  append32(metadata, op.getItemFlags().size());
  StringRef scope = op.getScope().value_or("");
  if (scope.empty())
    scope = plan.function.getSymName();
  StringRef library = op.getLibraryCell().value_or("");
  append64(metadata, scope.size());
  append64(metadata, library.size());
  append64(metadata, op.getTimeMultiplier().value_or(1));
  append32(metadata, static_cast<uint32_t>(op.getTimePrecision().value_or(0)));
  for (int32_t flag : op.getItemFlags())
    append32(metadata, static_cast<uint32_t>(flag));
  llvm::append_range(metadata, scope.bytes());
  llvm::append_range(metadata, library.bytes());
  return emitBytesConstant(plan, metadata);
}

LogicalResult
Encoder::encodeStringOutputFormat(FunctionPlan &plan,
                                  sim::SimStringOutputFormatOp op) {
  uint32_t metadataRegister = emitOutputFormatMetadata(plan, op);
  if (metadataRegister == kInvalidRegister)
    return op.emitOpError("cannot allocate output-format metadata register");
  SmallVector<uint32_t> inputs{metadataRegister};
  for (Value item : op.getItems())
    inputs.push_back(reg(plan, item));
  return emitIntrinsicRegisters(plan, kIntrinsicStringOutputFormat, inputs,
                                {reg(plan, op.getResult())});
}

LogicalResult Encoder::encodeDisplay(FunctionPlan &plan, sim::SimDisplayOp op) {
  uint32_t metadataRegister = emitOutputFormatMetadata(plan, op);
  if (metadataRegister == kInvalidRegister)
    return op.emitOpError("cannot allocate display metadata register");
  SmallVector<uint32_t> inputs{metadataRegister, reg(plan, op.getDescriptor())};
  for (Value item : op.getItems())
    inputs.push_back(reg(plan, item));
  return emitIntrinsicRegisters(plan, kIntrinsicDisplay, inputs, {});
}

uint64_t Encoder::emit(Instruction instruction) {
  instructions.push_back(instruction);
  return instructions.size() - 1;
}

std::pair<uint64_t, uint64_t> Encoder::addMap(FunctionPlan &destinationPlan,
                                              ValueRange destination,
                                              FunctionPlan &sourcePlan,
                                              ValueRange source) {
  uint64_t first = operandMaps.size();
  for (auto [destinationValue, sourceValue] :
       llvm::zip_equal(destination, source)) {
    uint32_t to = reg(destinationPlan, destinationValue);
    uint32_t from = reg(sourcePlan, sourceValue);
    // A recursive call also has identical plans, but writes the entry
    // arguments of a different frame. Only a CFG transfer can be elided.
    if (options.requireBytecode && &destinationPlan == &sourcePlan &&
        to == from && destinationValue.getParentBlock() !=
                          &destinationPlan.function.getBody().front())
      continue;
    operandMaps.push_back({to, from});
  }
  uint64_t count = operandMaps.size() - first;
  return {internOperandRun(first), count};
}

std::pair<uint64_t, uint64_t>
Encoder::addRegistersMap(ArrayRef<uint32_t> destinations,
                         FunctionPlan &sourcePlan, ValueRange source) {
  uint64_t first = operandMaps.size();
  for (auto [destination, sourceValue] : llvm::zip_equal(destinations, source))
    operandMaps.push_back({destination, reg(sourcePlan, sourceValue)});
  return {internOperandRun(first), destinations.size()};
}

LogicalResult Encoder::encodeFunctions() {
  for (FunctionPlan &plan : plans) {
    using RootSet = llvm::SparseBitVector<>;
    auto isManagedRoot = [&](uint32_t reg) {
      if (reg >= plan.layouts.size())
        return false;
      uint8_t kind = plan.layouts[reg].kind;
      return kind == Managed || kind == ManagedRef || kind == ArgumentRef ||
             kind == String;
    };
    auto addRoot = [&](RootSet &roots, Value value) {
      uint32_t valueRegister = reg(plan, value);
      if (isManagedRoot(valueRegister))
        roots.set(valueRegister);
    };

    // Plan embedded aggregate roots once per SSA value. The previous encoder
    // rediscovered every managed slot by scanning every register at every
    // collection point, then linearly searched the accumulated shadows. That
    // is quadratic for large UVM dispatchers and also emitted a redundant zero
    // for every dead aggregate slot at every safepoint.
    DenseMap<Value, SmallVector<uint32_t, 2>> aggregateShadows;
    DenseMap<uint32_t, unsigned> shadowIndices;
    SmallVector<std::pair<Value, uint32_t>> aggregateValues;
    aggregateValues.reserve(plan.registers.size());
    for (const auto &[value, source] : plan.registers)
      aggregateValues.emplace_back(value, source);
    llvm::sort(aggregateValues, [](const auto &lhs, const auto &rhs) {
      return lhs.second < rhs.second;
    });
    for (const auto &[value, source] : aggregateValues) {
      SmallVector<sim::ManagedHandleSlot, 2> slots;
      if (!sim::getManagedHandleSlots(value.getType(), slots))
        return plan.function.emitOpError(
            "value has no fixed bytecode managed root layout");
      if (slots.empty() || isManagedRoot(source))
        continue;
      SmallVector<uint32_t, 2> &valueShadows = aggregateShadows[value];
      valueShadows.reserve(slots.size());
      for (const sim::ManagedHandleSlot &slot : slots) {
        Layout layout;
        layout.kind = Managed;
        layout.width = 64;
        layout.size = 8;
        layout.offset = llvm::alignTo(plan.scratchSize, uint64_t{8});
        plan.scratchSize = layout.offset + layout.size;
        plan.layouts.push_back(layout);
        uint32_t shadow = plan.layouts.size() - 1;
        shadowIndices[shadow] = plan.managedRootShadows.size();
        plan.managedRootShadows.push_back(
            {value, slot.bitOffset, slot.kindMask, slot.conditional, shadow});
        valueShadows.push_back(shadow);
      }
    }
    auto addAggregateRoots = [&](RootSet &roots, Value value) {
      auto found = aggregateShadows.find(value);
      if (found == aggregateShadows.end())
        return;
      for (uint32_t shadow : found->second)
        roots.set(shadow);
    };

    // Scratch storage starts zeroed, so a register only needs clearing after
    // it may have acquired a root on the current CFG path. Compute that state
    // once and intersect it with SSA liveness at each collection point. The
    // former scheme cleared every dead root at every point, producing
    // quadratic bytecode for large randomization dispatchers.
    DenseMap<Operation *, RootSet> liveRoots;
    DenseMap<Operation *, RootSet> liveAggregateRoots;
    // Only values holding managed roots can enter a root set, so only their
    // liveness is needed. Find each one's live-out blocks from the blocks it
    // is live into, rather than building every block's full live set; a
    // function without roots needs none.
    DenseSet<Value> rootValues;
    for (const auto &[value, source] : plan.registers)
      if (isManagedRoot(source) || aggregateShadows.contains(value))
        rootValues.insert(value);
    if (!rootValues.empty()) {
      analysis::ValueLiveness liveness;
      DenseMap<Block *, SmallVector<Value>> liveOutRoots;
      for (Value value : rootValues) {
        // An observer reads what it captures when a wait takes it, so a
        // captured value lives as long as the observer.
        SmallVector<Value, 2> readers{value};
        for (Operation *user : value.getUsers())
          if (isa<sim::SimObserverBindOp>(user))
            llvm::append_range(readers, user->getResults());
        llvm::SmallPtrSet<Block *, 8> liveOut;
        for (Value reader : readers) {
          llvm::SmallPtrSet<Block *, 8> candidates;
          candidates.insert(reader.getParentBlock());
          for (Block *liveIn : liveness.getLiveInBlocks(reader))
            candidates.insert(liveIn->pred_begin(), liveIn->pred_end());
          for (Block *block : candidates)
            if (liveness.isLiveOut(reader, block) &&
                liveOut.insert(block).second)
              liveOutRoots[block].push_back(value);
        }
      }
      for (Block &block : plan.function.getBody()) {
        // LivenessBlockInfo::currentlyLiveValues recomputes the live range of
        // every value in the block for every queried operation. Large UVM
        // dispatch functions contain many allocation/call safepoints, making
        // that convenience API quadratic. A single backwards transfer gives
        // the same pre-operation set: discard definitions, then add operands.
        // Many values may be live at many collection points, so keep the roots
        // of the live values up to date instead of collecting them at each.
        llvm::SmallPtrSet<Value, 16> live;
        RootSet roots, aggregateRoots;
        // Values may share a register.
        DenseMap<uint32_t, unsigned> liveInRegister;
        auto addLive = [&](Value value) {
          if (!live.insert(value).second)
            return;
          if (liveInRegister[reg(plan, value)]++ == 0)
            addRoot(roots, value);
          addAggregateRoots(aggregateRoots, value);
        };
        auto removeLive = [&](Value value) {
          if (!live.erase(value))
            return;
          uint32_t valueRegister = reg(plan, value);
          if (--liveInRegister[valueRegister] == 0)
            roots.reset(valueRegister);
          if (auto found = aggregateShadows.find(value);
              found != aggregateShadows.end())
            for (uint32_t shadow : found->second)
              aggregateRoots.reset(shadow);
        };
        for (Value value : liveOutRoots.lookup(&block))
          addLive(value);
        for (Operation &operation : llvm::reverse(block)) {
          for (Value result : operation.getResults())
            removeLive(result);
          auto use = [&](ValueRange operands) {
            for (Value operand : operands)
              if (rootValues.contains(operand))
                addLive(operand);
          };
          use(operation.getOperands());
          for (Value operand : operation.getOperands())
            if (auto binding = operand.getDefiningOp<sim::SimObserverBindOp>())
              use(binding->getOperands());
          if (mayCollect(&operation)) {
            liveRoots[&operation] = roots;
            if (!aggregateRoots.empty())
              liveAggregateRoots[&operation] = aggregateRoots;
          }
        }
      }
    }
    const RootSet noRoots;
    auto rootsAt = [&](const DenseMap<Operation *, RootSet> &sets,
                       Operation &operation) -> const RootSet & {
      auto found = sets.find(&operation);
      return found == sets.end() ? noRoots : found->second;
    };
    DenseMap<Block *, RootSet> entryRoots;
    DenseMap<Block *, RootSet> entryAggregateRoots;
    // Visit the predecessors of a block before it where there is no loop. A
    // stack visits a block again for each path that leads to it.
    llvm::ReversePostOrderTraversal<Block *> order(
        &plan.function.getBody().front());
    SmallVector<Block *> blocks(order.begin(), order.end());
    DenseMap<Block *, unsigned> positions;
    for (auto [position, block] : llvm::enumerate(blocks))
      positions[block] = position;
    std::set<unsigned> pending;
    for (unsigned position = 0; position != blocks.size(); ++position)
      pending.insert(pending.end(), position);
    while (!pending.empty()) {
      Block *block = blocks[*pending.begin()];
      pending.erase(pending.begin());
      RootSet roots = entryRoots.lookup(block);
      RootSet aggregateRoots = entryAggregateRoots.lookup(block);
      for (BlockArgument argument : block->getArguments())
        addRoot(roots, argument);
      for (Operation &operation : *block) {
        if (mayCollect(&operation)) {
          roots &= rootsAt(liveRoots, operation);
          aggregateRoots = rootsAt(liveAggregateRoots, operation);
        }
        for (Value result : operation.getResults())
          addRoot(roots, result);
      }
      for (Block *successor : block->getSuccessors()) {
        bool changed = entryRoots[successor] |= roots;
        changed |= entryAggregateRoots[successor] |= aggregateRoots;
        if (changed)
          pending.insert(positions.lookup(successor));
      }
    }
    plan.firstInstruction = instructions.size();
    for (Block &block : plan.function.getBody()) {
      plan.blockPCs[&block] = instructions.size();
      RootSet roots = entryRoots.lookup(&block);
      RootSet aggregateRoots = entryAggregateRoots.lookup(&block);
      for (BlockArgument argument : block.getArguments())
        addRoot(roots, argument);
      for (Operation &operation : block) {
        if (mayCollect(&operation)) {
          RootSet dead = roots;
          dead.intersectWithComplement(rootsAt(liveRoots, operation));
          SmallVector<uint32_t> deadRegisters;
          for (unsigned deadRegister : dead)
            deadRegisters.push_back(deadRegister);
          emitDeadManagedClears(plan, deadRegisters);
          roots &= rootsAt(liveRoots, operation);

          const RootSet &liveShadows = rootsAt(liveAggregateRoots, operation);
          RootSet deadShadows = aggregateRoots;
          deadShadows.intersectWithComplement(liveShadows);
          deadRegisters.clear();
          for (unsigned deadShadow : deadShadows)
            deadRegisters.push_back(deadShadow);
          emitDeadManagedClears(plan, deadRegisters);
          for (unsigned liveShadow : liveShadows) {
            auto found = shadowIndices.find(liveShadow);
            if (found == shadowIndices.end())
              return operation.emitOpError(
                  "aggregate root shadow is not planned");
            const FunctionPlan::ManagedRootShadow &shadow =
                plan.managedRootShadows[found->second];
            SmallVector<uint32_t> inputs{
                reg(plan, shadow.value),
                emitU64Constant(plan, shadow.bitOffset)};
            uint32_t intrinsic = kIntrinsicManagedRootExtract;
            if (shadow.conditional) {
              intrinsic = kIntrinsicManagedCandidateRoot;
              inputs.push_back(emitU64Constant(plan, shadow.kindMask));
            }
            if (failed(emitIntrinsicRegisters(plan, intrinsic, inputs,
                                              {shadow.reg})))
              return failure();
          }
          aggregateRoots = liveShadows;
        }
        if (failed(encodeOperation(plan, &operation)))
          return failure();
        for (Value result : operation.getResults())
          addRoot(roots, result);
      }
    }
    for (auto [instruction, target] : plan.branches) {
      auto found = plan.blockPCs.find(target);
      if (found == plan.blockPCs.end())
        return plan.function.emitOpError("bytecode branch target is missing");
      instructions[instruction].immediate = found->second;
    }
    if (failed(emitContinuationEntries(plan)))
      return failure();
    if (failed(encodeContinuationOrdinals(plan)))
      return failure();
    plan.instructionCount = instructions.size() - plan.firstInstruction;
    plan.scratchSize = llvm::alignTo(plan.scratchSize, uint64_t{8});
  }
  return success();
}

// Instructions name a continuation by its ordinal among the function's
// continuation records, not by its id: ids are the cross-tier ABI and differ
// between instances of one definition, ordinals do not, so equal instances
// encode equal bodies that the image can share (two-tier B4).
LogicalResult Encoder::encodeContinuationOrdinals(FunctionPlan &plan) {
  llvm::DenseMap<uint64_t, uint32_t> ordinals;
  for (auto [ordinal, continuation] : llvm::enumerate(plan.continuations))
    ordinals.try_emplace(continuation.id, static_cast<uint32_t>(ordinal));
  auto ordinal = [&](uint64_t id) -> std::optional<uint32_t> {
    auto found = ordinals.find(id);
    if (found == ordinals.end())
      return std::nullopt;
    return found->second;
  };
  for (uint64_t pc = plan.firstInstruction; pc != instructions.size(); ++pc) {
    Instruction &instruction = instructions[pc];
    switch (instruction.opcode) {
    case Suspend:
    case Continue:
    case ProcessControl:
    case TaskCall:
      if (std::optional<uint32_t> found = ordinal(instruction.immediate))
        instruction.immediate = *found;
      else
        return plan.function.emitOpError(
            "bytecode instruction names a missing continuation");
      break;
    case VirtualTaskCall:
    case InterfaceTaskCall:
      if (std::optional<uint32_t> found = ordinal(instruction.auxiliary))
        instruction.auxiliary = *found;
      else
        return plan.function.emitOpError(
            "bytecode instruction names a missing continuation");
      break;
    default:
      break;
    }
  }
  return success();
}

bool Encoder::mayCollect(Operation *operation) {
  return operation->hasTrait<OpTrait::AllocatesManagedStorage>() ||
         analysis::mayRunForeignDesignCode(operation) ||
         isa<sim::SimGCSafepointOp, sim::SimCallOp, sim::SimClassDirectCallOp,
             sim::SimClassVirtualCallOp, sim::SimClassVirtualTaskCallOp>(
             operation);
}

void Encoder::emitDeadManagedClears(FunctionPlan &plan,
                                    ArrayRef<uint32_t> registers) {
  for (uint32_t reg : registers) {
    const Layout &layout = plan.layouts[reg];
    emit({Constant, 0, reg, 0, 0, 0, 0, addZeroConstant(layout)});
  }
}

LogicalResult Encoder::emitContinuationEntries(FunctionPlan &plan) {
  auto emitEntry = [&](uint32_t id, Block *block,
                       ArrayRef<ProcessFrameValue> slots) -> LogicalResult {
    uint64_t entryPC = instructions.size();
    auto restore = [&](ValueRange values,
                       ArrayRef<ProcessFrameValue> valueSlots,
                       bool consumeRoots) {
      if (values.size() != valueSlots.size())
        return failure();
      for (auto [argument, slot] : llvm::zip_equal(values, valueSlots)) {
        if (slot.valueOffset == UINT64_MAX) {
          uint32_t destination = reg(plan, argument);
          emit({Constant, 0, destination, 0, 0, 0, 0,
                addZeroConstant(plan.layouts[destination])});
          continue;
        }
        if (slot.storageSize > UINT32_MAX ||
            (slot.hasSecondaryStorage() && slot.storageSize > UINT32_MAX / 2))
          return failure();
        uint64_t transferSize =
            slot.storageSize * (slot.hasSecondaryStorage() ? 2 : 1);
        emitFrameTransfer(plan, LoadFrame, argument, slot.valueOffset,
                          static_cast<uint32_t>(transferSize),
                          slot.isFourState() ? slot.unknownOffset : UINT64_MAX);
        if (consumeRoots)
          for (const sim::ManagedHandleSlot &root : slot.managedRootSlots)
            emit({ClearFrameRoot,
                  static_cast<uint16_t>(root.conditional ? 1 : 0),
                  root.conditional ? root.kindMask : 0, 0, 0, 0, 0,
                  slot.valueOffset + root.bitOffset});
      }
      return success();
    };
    Block *functionEntry = &plan.function.getBody().front();
    // Scratch registers are intentionally cleared for every dispatch. Entry
    // captures are immutable SSA values and may remain live in any resumed
    // block even after suspension-live threading has made block operands
    // explicit, so reconstruct them at every non-entry continuation.
    if (id != 0 && failed(restore(functionEntry->getArguments(),
                                  plan.frame->getEntryCaptureLayout(),
                                  /*consumeRoots=*/false)))
      return plan.function.emitOpError(
          "canonical entry capture exceeds the bytecode ABI limit");
    if (failed(restore(block->getArguments(), slots,
                       /*consumeRoots=*/id != 0)))
      return plan.function.emitOpError(
          "canonical frame transfer exceeds the bytecode ABI limit");
    if (id == 0)
      // Entry captures remain resident in the canonical frame across every
      // suspension. Record their precise managed leaves explicitly because an
      // aggregate register's top-level bytecode kind does not reveal them.
      for (const ProcessFrameValue &slot : plan.frame->getEntryCaptureLayout())
        if (slot.valueOffset != UINT64_MAX)
          for (const sim::ManagedHandleSlot &root : slot.managedRootSlots)
            emit({FrameRoot, static_cast<uint16_t>(root.conditional ? 1 : 0),
                  root.conditional ? root.kindMask : 0, 0, 0, 0, 0,
                  slot.valueOffset + root.bitOffset});
    uint64_t jump = emit({Jump});
    instructions[jump].immediate = plan.blockPCs.lookup(block);
    auto rank = plan.blockScheduleRanks.find(block);
    if (rank == plan.blockScheduleRanks.end())
      return plan.function.emitOpError(
          "continuation block has no schedule rank");
    plan.continuations.push_back({plan.index, id, entryPC, rank->second});
    return success();
  };
  Block *entry = &plan.function.getBody().front();
  if (!plan.frame) {
    plan.continuations.push_back(
        {plan.index, 0, plan.blockPCs.lookup(entry), UINT32_MAX});
    for (auto [block, id] : plan.callableControlContinuations)
      plan.continuations.push_back(
          {plan.index, id, plan.blockPCs.lookup(block), UINT32_MAX});
    llvm::sort(plan.continuations,
               [](const Continuation &left, const Continuation &right) {
                 return left.id < right.id;
               });
    return success();
  }
  if (failed(emitEntry(0, entry, plan.frame->getEntryCaptureLayout())))
    return failure();
  DenseMap<uint32_t, Block *> continuationBlocks;
  for (const ProcessSuspension &suspension : plan.frame->getSuspensions())
    continuationBlocks.try_emplace(suspension.continuationID,
                                   suspension.continuation);
  for (uint32_t id : plan.frame->getContinuations()) {
    if (id == 0)
      continue;
    auto continuation = continuationBlocks.find(id);
    if (continuation == continuationBlocks.end())
      return plan.function.emitOpError("missing continuation block");
    if (failed(emitEntry(id, continuation->second,
                         plan.frame->getContinuationLayout(id))))
      return failure();
  }
  llvm::sort(plan.continuations,
             [](const Continuation &left, const Continuation &right) {
               return left.id < right.id;
             });
  return success();
}

LogicalResult Encoder::emitConstant(FunctionPlan &plan, Value result,
                                    const APInt &value, const APInt *unknown) {
  uint32_t destination = reg(plan, result);
  Layout layout = plan.layouts[destination];
  emit({Constant, 0, destination, 0, 0, 0, 0,
        addConstant(layout, value, unknown)});
  return success();
}

uint32_t Encoder::getVPIProfile() {
  analysis::SimulationVPIAnalysis vpi =
      analysis::SimulationVPIAnalysis::compute(design);
  if (options.vpi != "auto") {
    std::optional<schedule::ComputeVPIMode> mode =
        schedule::symbolizeComputeVPIMode(options.vpi);
    if (!mode) {
      design.emitOpError(
          "bytecode VPI profile must be auto, off, read, or full");
      return UINT32_MAX;
    }
    vpi = analysis::SimulationVPIAnalysis::forMode(*mode);
  }
  uint32_t profile = 0;
  if (vpi.allowsRead())
    profile |= kDatabaseProfileRead;
  if (vpi.allowsWrite())
    profile |= kDatabaseProfileWrite;
  return profile;
}

SmallVector<uint8_t> Encoder::serializeBytecode() {
  return serializeBytecodeImage(plans, instructions, operandMaps, constants,
                                intrinsicSignatures, intrinsicSites,
                                captureRecords, state);
}

SmallVector<uint8_t>
Encoder::serializeDatabase(uint32_t profile, bool includeStatements,
                           const llvm::DenseSet<uint64_t> &exportWrittenStorage,
                           const llvm::DenseSet<uint64_t> &exportWrittenNets) {
  return serializeDesignDatabase(design, profile, includeStatements,
                                 state.storageOffsets, state.netOffsets,
                                 state.driverOffsets, exportWrittenStorage,
                                 exportWrittenNets);
}

} // namespace bytecode

namespace {

class EncodeTalosSimToBytecodePass final
    : public impl::EncodeTalosSimToBytecodePassBase<
          EncodeTalosSimToBytecodePass> {
public:
  using Base =
      impl::EncodeTalosSimToBytecodePassBase<EncodeTalosSimToBytecodePass>;
  using Base::Base;

  void runOnOperation() override {
    ModuleOp module = getOperation();
    auto layoutAttr = module->getAttrOfType<StringAttr>("llvm.data_layout");
    if (!layoutAttr) {
      module.emitError(
          "bytecode encoding requires an explicit llvm.data_layout");
      return signalPassFailure();
    }
    llvm::Expected<llvm::DataLayout> parsed =
        llvm::DataLayout::parse(layoutAttr.getValue());
    if (!parsed) {
      module.emitError() << "invalid LLVM data layout: "
                         << llvm::toString(parsed.takeError());
      return signalPassFailure();
    }
    unsigned pointerBits = parsed->getPointerSizeInBits();
    if (!parsed->isLittleEndian() || (pointerBits != 32 && pointerBits != 64)) {
      module.emitError("bytecode encoding requires a little-endian target "
                       "with 32-bit or 64-bit pointers");
      return signalPassFailure();
    }
    SmallVector<sim::SimDesignOp> designs;
    sim::forEachDesignOp(
        module, [&](sim::SimDesignOp design) { designs.push_back(design); });
    if (designs.size() != 1) {
      module.emitError(
          "bytecode encoding requires exactly one simulation design");
      return signalPassFailure();
    }
    if (failed(verifyFunctionalCoverageSchemaBeforeBackend(module)))
      return signalPassFailure();
    // Simulation IR can enter the compiler here (IEEE 1800-2023 4.4.2.9).
    if (failed(analysis::verifyPostponedChanges(designs.front())))
      return signalPassFailure();
    SimulationBytecodeOptions options;
    options.vpi = vpi;
    options.requireBytecode = requireBytecode;
    options.pruneNative = pruneNative;
    FailureOr<EncodedSimulationDesign> encoded =
        encodeSimulationDesign(designs.front(), options);
    if (failed(encoded))
      return signalPassFailure();
    OpBuilder builder(module.getContext());
    auto asI8 = [](ArrayRef<uint8_t> bytes) {
      return ArrayRef<int8_t>(reinterpret_cast<const int8_t *>(bytes.data()),
                              bytes.size());
    };
    runtime::set<runtime::BytecodeImage>(
        module, builder.getDenseI8ArrayAttr(asI8(encoded->bytecode)));
    // Freeze the proof with the bytecode before native rewrites can remove
    // import sites from the remaining simulation IR.
    auto flags = static_cast<runtime::ExecutionFlags>(encoded->executionFlags);
    if (dpi::has<dpi::HasExports>(module) &&
        analysis::DPIEffectAnalysis::exportsAreUnreachable(module, flags))
      flags |= runtime::ExecutionFlags::UnreachableDPIExports;
    runtime::setExecutionFlags(module, flags);
    runtime::set<runtime::StateBits>(
        module, builder.getI64IntegerAttr(encoded->stateBitCount));
    bool classBitstream = runtime::has<runtime::ClassBitstreamBlob>(module);
    runtime::setFeatures(module, runtime::Features::EventSnapshots,
                         encoded->requiresEventSnapshotFeature);
    // An exchange needs no history before its first repeated pulse.
    // scheduler_cohort starts tracking then (4.4.2). Merely encoding a
    // fallback body must leave the generated clock loop's fast paths on.
    bool trackCohorts =
        module
            .walk([](sim::SimSchedulerCohortOp query) {
              return schedule::has<schedule::Field::ExchangeState>(query)
                         ? WalkResult::advance()
                         : WalkResult::interrupt();
            })
            .wasInterrupted();
    runtime::setFeatures(module, runtime::Features::SchedulerCohort,
                         trackCohorts);
    runtime::setFeatures(module, runtime::Features::DynamicScan,
                         encoded->requiresDynamicScanFeature);
    runtime::setFeatures(module, runtime::Features::ContainerBitstream,
                         encoded->requiresContainerBitstreamFeature);
    runtime::setFeatures(module, runtime::Features::RecursiveBitstream,
                         encoded->requiresRecursiveBitstreamFeature);
    runtime::setFeatures(module, runtime::Features::ClassBitstream,
                         classBitstream);
    runtime::setFeatures(module, runtime::Features::ClassBitstreamBytecode,
                         requireBytecode && classBitstream);
    SmallVector<int64_t> sampledRanges;
    sampledRanges.reserve(encoded->sampledRanges.size() * 2);
    for (const SimulationSampledRange &range : encoded->sampledRanges) {
      sampledRanges.push_back(static_cast<int64_t>(range.bitOffset));
      sampledRanges.push_back(static_cast<int64_t>(range.bitWidth));
    }
    runtime::set<runtime::SampledRanges>(
        module, builder.getDenseI64ArrayAttr(sampledRanges));
    if (!encoded->designDatabase.empty())
      runtime::set<runtime::DesignDatabase>(
          module, builder.getDenseI8ArrayAttr(asI8(encoded->designDatabase)));
    else
      runtime::remove<runtime::DesignDatabase>(module);
    llvm::StringMap<sim::SimFuncOp> functions;
    sim::forEachDesignOp(designs.front(), [&](sim::SimFuncOp function) {
      functions[function.getSymName()] = function;
      runtime::remove<runtime::BytecodeFunction>(function);
      runtime::remove<runtime::BytecodeNativeMethod>(function);
      runtime::remove<runtime::BytecodeSynchronousTask>(function);
      runtime::remove<runtime::BytecodeScratchSize>(function);
      runtime::remove<runtime::BytecodeScratchAlignment>(function);
      runtime::remove<runtime::BytecodeTwoStateLogicRegisters>(function);
    });
    for (const SimulationBytecodeFunction &function : encoded->functions) {
      sim::SimFuncOp source = functions.lookup(function.symbol);
      runtime::set<runtime::BytecodeFunction>(
          source, builder.getI32IntegerAttr(function.index));
      if (function.nativeMethodEntry)
        runtime::mark<runtime::BytecodeNativeMethod>(source);
      if (function.synchronousTaskEntry)
        runtime::mark<runtime::BytecodeSynchronousTask>(source);
      runtime::set<runtime::BytecodeScratchSize>(
          source, builder.getI64IntegerAttr(function.scratchSize));
      runtime::set<runtime::BytecodeScratchAlignment>(
          source, builder.getI64IntegerAttr(function.scratchAlignment));
      runtime::set<runtime::BytecodeTwoStateLogicRegisters>(
          source, builder.getI32IntegerAttr(function.twoStateLogicRegisters));
    }
  }
};

} // namespace

FailureOr<SimulationSampledStatePlan>
planSimulationSampledState(sim::SimDesignOp design) {
  auto sampleUses = bytecode::collectSampledAccesses(design);
  if (failed(sampleUses))
    return failure();
  bytecode::freezeSampledPlacement(design, *sampleUses);
  FailureOr<bytecode::StateLayout> state = bytecode::buildStateLayout(design);
  if (failed(state))
    return failure();
  FailureOr<SmallVector<SimulationSampledRange>> ranges =
      bytecode::planSampledRanges(design, *state, *sampleUses);
  if (failed(ranges))
    return failure();
  SimulationSampledStatePlan result;
  result.ranges = std::move(*ranges);
  result.stateBitCount = state->bits;
  if (!result.ranges.empty())
    result.executionFlags = TALOS_RT_EXECUTION_PREPONED_SNAPSHOT;
  return result;
}

FailureOr<EncodedSimulationDesign>
encodeSimulationDesign(sim::SimDesignOp design,
                       const SimulationBytecodeOptions &options) {
  ModuleOp module = design->getParentOfType<ModuleOp>();
  if (!module)
    return design.emitOpError("requires a containing module");
  auto layoutAttr = module->getAttrOfType<StringAttr>("llvm.data_layout");
  if (!layoutAttr)
    return design.emitOpError("requires an explicit llvm.data_layout");
  llvm::Expected<llvm::DataLayout> parsed =
      llvm::DataLayout::parse(layoutAttr.getValue());
  if (!parsed) {
    design.emitOpError() << "invalid LLVM data layout: "
                         << llvm::toString(parsed.takeError());
    return failure();
  }
  unsigned pointerBits = parsed->getPointerSizeInBits();
  if (!parsed->isLittleEndian() || (pointerBits != 32 && pointerBits != 64))
    return design.emitOpError("bytecode encoding requires a little-endian "
                              "target with 32-bit or 64-bit pointers");
  bytecode::Encoder encoder(design, options, *parsed);
  return encoder.encode();
}

} // namespace talos
