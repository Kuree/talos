//===- SimulationStatePlaneMaterialization.cpp - Native state globals -===//

#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Analysis/ActivationMemoryAnalysis.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Analysis/VPIGateExposureAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Runtime/RuntimeDialect.h"
#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/LLVM/ClockedGuardLayout.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHandle.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/bit.h"
#include "llvm/IR/DataLayout.h"

#include <map>

using namespace mlir;

namespace talos::detail {

// The two-state record (the runtime's TwoStateNBAAccumulator) omits the X/Z
// field and keeps every other field, in order, after closing its hole.
static constexpr uint64_t nbaUnknownBytes =
    sizeof(talos_rt_generated_nba_accumulator_256::unknown);
static_assert(
    sizeof(talos_rt_generated_nba_accumulator_256::value) == 32 &&
        nbaUnknownBytes == 32 &&
        sizeof(talos_rt_generated_nba_accumulator_256::write_mask) == 32 &&
        sizeof(talos_rt_generated_nba_accumulator_256::valid) == 4 &&
        sizeof(talos_rt_generated_nba_accumulator_256::exec_region) == 4 &&
        sizeof(talos_rt_generated_nba_accumulator_256::transient) == 32,
    "schedule::getNBAAccumulatorFieldBytes describes this record");

std::optional<uint64_t>
getNBAAccumulatorFieldOffset(schedule::NBAAccumulatorField field,
                             bool twoState) {
  using Field = schedule::NBAAccumulatorField;
  using Record = talos_rt_generated_nba_accumulator_256;
  uint64_t offset = 0;
  switch (field) {
  case Field::Value:
    offset = offsetof(Record, value);
    break;
  case Field::Unknown:
    if (twoState)
      return std::nullopt;
    offset = offsetof(Record, unknown);
    break;
  case Field::WriteMask:
    offset = offsetof(Record, write_mask);
    break;
  case Field::Valid:
    offset = offsetof(Record, valid);
    break;
  case Field::ExecRegion:
    offset = offsetof(Record, exec_region);
    break;
  case Field::Transient:
    offset = offsetof(Record, transient);
    break;
  }
  if (twoState && offset > offsetof(Record, unknown))
    offset -= nbaUnknownBytes;
  return offset;
}

schedule::NativeNBAIndexLoadOp
loadNBAIndex(OpBuilder &builder, Location location, schedule::NBAIndex index,
             uint64_t word, std::optional<uint32_t> root,
             bool canonicalCapture) {
  auto load = schedule::NativeNBAIndexLoadOp::create(builder, location, index,
                                                     Value(), word);
  load.setRoot(root);
  load.setCanonicalCapture(canonicalCapture);
  return load;
}

schedule::NativeNBAIndexStoreOp
storeNBAIndex(OpBuilder &builder, Location location, Value value,
              schedule::NBAIndex index, uint64_t word,
              std::optional<uint32_t> root, bool canonicalCapture) {
  auto store = schedule::NativeNBAIndexStoreOp::create(builder, location, value,
                                                       index, Value(), word);
  store.setRoot(root);
  store.setCanonicalCapture(canonicalCapture);
  return store;
}

uint64_t getNBAAccumulatorRecordBytes(bool twoState) {
  return sizeof(talos_rt_generated_nba_accumulator_256) -
         (twoState ? nbaUnknownBytes : 0);
}

FailureOr<NativeStateLayout>
buildNativeStateLayout(ModuleOp module, const llvm::DataLayout &dataLayout) {
  FailureOr<analysis::NativeStateLayoutAnalysis> analyzed =
      analysis::NativeStateLayoutAnalysis::compute(module);
  if (failed(analyzed))
    return failure();
  NativeStateLayout layout;
  static_cast<analysis::NativeStateLayoutAnalysis &>(layout) =
      std::move(*analyzed);
  layout.packedStorage =
      std::make_shared<PackedStorageLayout>(module, dataLayout);
  return layout;
}

void materializeNativeStatePlanes(ModuleOp module,
                                  const NativeStateLayout &layout) {
  OpBuilder builder(module.getContext());
  Location location = module.getLoc();
  // The private guard word supports the existing unaligned scalar windows.
  uint64_t bytes = (layout.bitCount + 7) / 8 + sizeof(uint64_t);
  Type array = LLVM::LLVMArrayType::get(builder.getI8Type(), bytes);
  for (schedule::StatePlane plane :
       {schedule::StatePlane::Value, schedule::StatePlane::Unknown}) {
    StringRef name = schedule::getStatePlaneGlobalName(plane);
    builder.setInsertionPointToStart(module.getBody());
    auto global =
        LLVM::GlobalOp::create(builder, location, array, false,
                               LLVM::Linkage::Internal, name, Attribute{}, 8);
    SmallVector<Attribute> hints;
    for (auto design : module.getOps<sim::SimDesignOp>()) {
      auto controls = schedule::get<schedule::Field::EvalNBAResetRoots>(design);
      if (!controls)
        continue;
      auto entries = controls.asArrayRef();
      for (size_t i = 0; i + 2 < entries.size(); i += 3) {
        uint64_t root = entries[i];
        constexpr auto tag = analysis::ActivationMemoryAnalysis::netRootTag;
        bool net = root & tag;
        auto id = root & ~tag;
        const auto &handles = net ? layout.nets : layout.storage;
        const auto &offsets = net ? layout.netOffsets : layout.storageOffsets;
        auto at = offsets.find(id);
        auto handle = handles.find(id);
        if (at == offsets.end() || handle == handles.end())
          continue;
        talos_rt_stable_handle_v1 decoded{};
        if (!talos_rt_stable_handle_decode(handle->second, &decoded))
          continue;
        auto *bound = layout.findBound(decoded.id);
        if (!bound || bound->width != 1 || bound->offset != at->second)
          continue;
        bool high = plane == schedule::StatePlane::Value && entries[i + 1];
        int64_t strength = high ? entries[i + 2] : -entries[i + 2];
        hints.push_back(builder.getStrArrayAttr(
            {(llvm::Twine(kNBAResetBit) + llvm::Twine(at->second)).str(),
             std::to_string(strength)}));
      }
    }
    if (!hints.empty())
      global.setTargetSpecificAttrsAttr(builder.getArrayAttr(hints));
    auto *block = new Block;
    global.getInitializerRegion().push_back(block);
    builder.setInsertionPointToStart(block);
    LLVM::ReturnOp::create(builder, location,
                           LLVM::ZeroOp::create(builder, location, array));
  }
  if (!layout.guardedHandles.empty()) {
    // Every guarded root starts slow: until the runtime binds the bitset to
    // an installed plan, each guarded access asks the runtime.
    uint32_t maximum = *llvm::max_element(layout.guardedHandles);
    uint64_t words = uint64_t{maximum} / 64 + 1;
    auto i64 = builder.getI64Type();
    builder.setInsertionPointToStart(module.getBody());
    LLVM::GlobalOp::create(
        builder, location, LLVM::LLVMArrayType::get(i64, words), false,
        LLVM::Linkage::Internal, stateSlowRootsName,
        DenseElementsAttr::get(
            RankedTensorType::get({static_cast<int64_t>(words)}, i64),
            APInt::getAllOnes(64)),
        8);
  }

  struct Initial {
    uint64_t width;
    uint64_t value;
    uint64_t unknown;
  };
  std::map<uint64_t, Initial> roots;
  // IEEE 1800-2023 6.8, Table 6-7: two-state variables start at zero and
  // four-state variables start at X, independently of their packed width.
  for (const auto &bound : layout.bounds)
    roots[bound.offset] = {bound.width, 0, bound.fourState};
  // Variable defaults are part of allocating the state image, before either
  // execution tier starts. Do not express them as process stores: that would
  // introduce fictitious writers and change scheduling/observation proofs.
  llvm::DenseSet<uint64_t> storageOffsets;
  for (const auto &[id, offset] : layout.storageOffsets)
    storageOffsets.insert(offset);
  // A user-defined net and each contribution read by its resolver start
  // with the data type's default, including member initializers (6.7.3).
  // A real has no Z representation. A delay leaves the default in place
  // until the first delivery.
  llvm::DenseSet<uint64_t> typedNets;
  for (auto design : module.getOps<sim::SimDesignOp>())
    for (auto net : design.getOps<sim::SimNetDeclOp>())
      if (sim::has<sim::metadata::UserDefinedNet>(net) ||
          isa<FloatType>(net.getType()))
        typedNets.insert(net.getId());
  for (const auto &net : layout.netLayouts)
    if (typedNets.contains(net.id))
      storageOffsets.insert(net.offset);
  for (const auto &driver : layout.driverLayouts)
    if (typedNets.contains(driver.netId))
      storageOffsets.insert(driver.offset);
  for (const auto &bound : layout.bounds) {
    if (!storageOffsets.contains(bound.offset))
      continue;
    // IEEE 1800-2023 6.7: an input wire reads Z until its implicit driver
    // runs. Give its private backing the same initial planes as a wire.
    if (bound.initiallyUndriven) {
      roots[bound.offset] = {bound.width, bound.fourState, bound.fourState};
      continue;
    }
    // A declared initial value replaces a 2-state storage's zero: its set
    // bits become one-valued runs.
    if (bound.initialValue) {
      const llvm::APInt &bits = *bound.initialValue;
      roots.erase(bound.offset);
      for (unsigned position = 0; position != bits.getBitWidth();) {
        bool value = bits[position];
        unsigned end = position + 1;
        while (end != bits.getBitWidth() && bits[end] == value)
          ++end;
        roots.emplace(bound.offset + position,
                      Initial{end - position, value, 0});
        position = end;
      }
      continue;
    }
    // IEEE 1800-2023 7.2.2: struct member defaults are part of the type's
    // default value, so such storage starts from its exact default planes.
    if (analysis::hasExplicitDefault(bound.type)) {
      analysis::DefaultStoragePlanes planes =
          analysis::getDefaultStoragePlanes(bound.type);
      roots.erase(bound.offset);
      unsigned width = planes.value.getBitWidth();
      for (unsigned position = 0; position != width;) {
        bool value = planes.value[position];
        bool unknown = planes.unknown[position];
        unsigned end = position + 1;
        while (end != width && planes.value[end] == value &&
               planes.unknown[end] == unknown)
          ++end;
        roots.emplace(bound.offset + position,
                      Initial{end - position, value, unknown});
        position = end;
      }
      continue;
    }
    if (!bound.fourState)
      continue;
    APInt mask = analysis::getDefaultUnknownMask(bound.type);
    if (mask.isAllOnes())
      continue;
    roots.erase(bound.offset);
    // Enumerate set runs word by word. Shifting the entire APInt for every
    // narrow array element would make initialization planning quadratic.
    for (unsigned wordIndex = 0; wordIndex < mask.getNumWords(); ++wordIndex) {
      uint64_t word = mask.getRawData()[wordIndex];
      while (word) {
        unsigned low = llvm::countr_zero(word);
        unsigned width = llvm::countr_one(word >> low);
        roots.emplace(bound.offset + uint64_t(wordIndex) * 64 + low,
                      Initial{width, 0, 1});
        word &= width == 64 ? 0 : ~(((uint64_t{1} << width) - 1) << low);
      }
    }
  }
  for (const auto &driver : layout.driverLayouts) {
    if (typedNets.contains(driver.netId))
      continue;
    auto &initial = roots.at(driver.offset);
    initial.value = !driver.initialX;
    // A released integer low bank holds 1 because its one strength is highz.
    if (native::get<native::TwoState>(module) && driver.strengthBank) {
      initial.unknown = 0;
      initial.value = *driver.strengthBank == 0;
    }
  }
  auto resolve = [](Initial state, sim::NetResolutionKind resolution) {
    // IEEE 1800-2023 6.6.5, 6.6.6, 6.7.1: undriven nets start at Z,
    // pull/supply nets at their implicit value, and trireg at X.
    switch (resolution) {
    case sim::NetResolutionKind::Tri0:
    case sim::NetResolutionKind::Supply0:
      state.value = state.unknown = 0;
      break;
    case sim::NetResolutionKind::Tri1:
    case sim::NetResolutionKind::Supply1:
      state.value = 1;
      state.unknown = 0;
      break;
    case sim::NetResolutionKind::TriReg:
      state.value = 0;
      break;
    default:
      break;
    }
    return state;
  };
  llvm::DenseMap<uint64_t,
                 SmallVector<std::pair<uint64_t, sim::NetResolutionKind>>>
      overrides;
  // Connectivity only records connected bits. Visit those sparse facts, not
  // every bit of an otherwise uniform net or a large unpacked variable.
  for (const auto &[logical, canonical] : layout.connectivityCanonical) {
    auto found = layout.connectivityResolutions.find(canonical);
    if (found != layout.connectivityResolutions.end())
      overrides[logical.first].push_back({logical.second, found->second});
  }
  for (const auto &net : layout.netLayouts) {
    if (typedNets.contains(net.id))
      continue;
    Initial base = roots.at(net.offset);
    base.value = net.fourState;
    Initial ordinary = resolve(base, net.resolution);
    auto &bits = overrides[net.id];
    llvm::sort(bits, [](auto a, auto b) { return a.first < b.first; });
    SmallVector<std::pair<uint64_t, Initial>> pieces;
    auto append = [&](uint64_t offset, uint64_t width, Initial state) {
      if (!pieces.empty()) {
        auto &[previous, value] = pieces.back();
        if (previous + value.width == offset && value.value == state.value &&
            value.unknown == state.unknown) {
          value.width += width;
          return;
        }
      }
      pieces.push_back({offset, {width, state.value, state.unknown}});
    };
    roots.erase(net.offset);
    uint64_t position = 0;
    for (auto [bit, resolution] : bits) {
      Initial effective = resolve(base, resolution);
      if (effective.value == ordinary.value &&
          effective.unknown == ordinary.unknown)
        continue;
      if (position < bit)
        append(net.offset + position, bit - position, ordinary);
      append(net.offset + bit, 1, effective);
      position = bit + 1;
    }
    if (position < net.width)
      append(net.offset + position, net.width - position, ordinary);
    for (auto [offset, state] : pieces)
      roots.emplace(offset, state);
  }

  // Two states have no Z for a contribution that nothing has driven yet, such
  // as a clocking output's (IEEE 1800-2023 14.16.2). On a tri1 bit it starts
  // at the value of the pull (6.6.5), so that a first drive of 0 is a change
  // and the bits beside it keep the pull.
  if (native::get<native::TwoState>(module)) {
    auto isTri1 = [](sim::NetResolutionKind resolution) {
      return resolution == sim::NetResolutionKind::Tri1;
    };
    llvm::DenseMap<uint64_t, sim::NetResolutionKind> resolutions;
    for (const auto &net : layout.netLayouts)
      resolutions.try_emplace(net.id, net.resolution);
    for (const auto &driver : layout.driverLayouts) {
      auto net = resolutions.find(driver.netId);
      if (driver.strengthBank || driver.initialX || net == resolutions.end() ||
          typedNets.contains(driver.netId))
        continue;
      roots.erase(driver.offset);
      auto append = [&](uint64_t low, uint64_t high, bool value) {
        if (low != high)
          roots.emplace(driver.offset + low, Initial{high - low, value, 0});
      };
      uint64_t position = 0;
      bool ordinary = isTri1(net->second);
      if (auto bits = overrides.find(driver.netId); bits != overrides.end())
        for (auto [bit, resolution] : bits->second) {
          if (bit >= driver.width || isTri1(resolution) == ordinary)
            continue;
          append(position, bit, ordinary);
          append(bit, bit + 1, !ordinary);
          position = bit + 1;
        }
      append(position, driver.width, ordinary);
    }
  }

  SmallVector<uint64_t> fills;
  for (auto [offset, state] : roots) {
    if (native::get<native::TwoState>(module)) {
      state.value &= !state.unknown;
      state.unknown = 0;
    }
    if (!state.width || (!state.value && !state.unknown))
      continue;
    size_t size = fills.size();
    if (size && fills[size - 4] + fills[size - 3] == offset &&
        fills[size - 2] == state.value && fills[size - 1] == state.unknown) {
      fills[size - 3] += state.width;
      continue;
    }
    llvm::append_range(fills, ArrayRef<uint64_t>{offset, state.width,
                                                 state.value, state.unknown});
  }
  builder.setInsertionPointToStart(module.getBody());
  auto tensor =
      RankedTensorType::get({int64_t(fills.size())}, builder.getI64Type());
  LLVM::GlobalOp::create(
      builder, location,
      LLVM::LLVMArrayType::get(builder.getI64Type(), fills.size()), true,
      LLVM::Linkage::Internal, "__talos_state_initializers_v1",
      DenseIntElementsAttr::get(tensor, ArrayRef<uint64_t>(fills)), 8);
}

static void createI64Table(OpBuilder &builder, Location location,
                           StringRef name, ArrayRef<uint64_t> values) {
  Type i64 = builder.getI64Type();
  auto tensor = RankedTensorType::get({int64_t(values.size())}, i64);
  LLVM::GlobalOp::create(builder, location,
                         LLVM::LLVMArrayType::get(i64, values.size()),
                         /*constant=*/true, LLVM::Linkage::Internal, name,
                         DenseIntElementsAttr::get(tensor, values), 8);
}

// IEEE 1800-2023 38.32: VPI may give a gate without a delay specification
// delays. Each bytecode store of the gate's output names its site, in the
// order of sim::buildVPIGateSiteTable, which this table keeps; the runtime
// moves the bodies that drive the gate to bytecode.
static LogicalResult
materializeVPIGateSites(ModuleOp module, sim::SimDesignOp design,
                        const NativeStateLayout &stateLayout) {
  if (module.lookupSymbol(vpiGateSitesGlobalName))
    return success();
  FailureOr<sim::VPIGateSiteTable> table = sim::buildVPIGateSiteTable(design);
  if (failed(table))
    return failure();
  if (table->sites.empty())
    return success();
  // The runtime selects the tier of a spawned process at each of its
  // activations, so it moves those that drive the gate to their bytecode once
  // the gate has delays. A kernel or eval body made from a gate's code and
  // not spawned runs only where the native plan calls it, without that
  // selection, whether or not it also has bytecode (--bytecode-scope=all):
  // the runtime hands its owners to their source processes, or the plan to
  // the runtime, instead.
  constexpr schedule::EvalRole planCode = schedule::EvalRole::ClockedKernel |
                                          schedule::EvalRole::FusedKernel |
                                          schedule::EvalRole::EvalBody;
  llvm::DenseSet<StringRef> spawned;
  design.walk(
      [&](sim::SimSpawnOp spawn) { spawned.insert(spawn.getCallee()); });
  SmallVector<uint64_t> siteFlags(table->sites.size(), 0);
  SmallVector<std::array<uint64_t, 2>> functions;
  SmallVector<std::pair<sim::SimFuncOp, uint64_t>> runtimeBodies;
  for (auto [site, function] : table->drives) {
    if (!spawned.contains(function.getSymName()) &&
        schedule::bitEnumContainsAny(schedule::getEvalRoles(function),
                                     planCode))
      siteFlags[site] |= TALOS_RT_VPI_GATE_SITE_PLAN_CODE;
    else if (auto index = runtime::get<runtime::BytecodeFunction>(function)) {
      functions.push_back(
          {table->sites[site].codeUnit, index.getValue().getZExtValue()});
      runtimeBodies.push_back({function, index.getValue().getZExtValue()});
    } else
      return function.emitOpError("drives a VPI-writable gate's output but "
                                  "has no bytecode body");
  }
  llvm::sort(functions);
  functions.erase(std::unique(functions.begin(), functions.end()),
                  functions.end());
  // IEEE 1800-2023 38.36.1: a value change callback on what a body publishes
  // before one of its site drives, in the same activation, may give the gate
  // delays (38.32) that drive must use. The runtime moves such a body to
  // bytecode once a callback watches state its exposed ranges overlap. Plan
  // code needs no rows: a watch transfers the owners that write the watched
  // state to their source processes (OwnerRevocation.cpp).
  llvm::sort(runtimeBodies, [](const auto &lhs, const auto &rhs) {
    return lhs.second < rhs.second;
  });
  runtimeBodies.erase(std::unique(runtimeBodies.begin(), runtimeBodies.end()),
                      runtimeBodies.end());
  analysis::VPIGateExposureAnalysis exposureAnalysis(design);
  SmallVector<std::array<uint64_t, 3>> exposures;
  for (auto [function, bytecode] : runtimeBodies) {
    FailureOr<analysis::VPIGateExposure> exposure =
        exposureAnalysis.analyze(function);
    if (failed(exposure))
      return failure();
    SmallVector<std::pair<uint64_t, uint64_t>> bits;
    bool unknown = exposure->unknown;
    for (const auto &range : exposure->ranges) {
      if (range.resource == schedule::ComputeResourceKind::Storage) {
        auto offset = stateLayout.storageOffsets.find(range.descriptor);
        if (offset == stateLayout.storageOffsets.end()) {
          unknown = true;
          continue;
        }
        bits.push_back({offset->second + range.low, range.width});
        continue;
      }
      // A net bit changes every net bit connected to it (port collapsing).
      for (uint64_t bit = range.low; bit != range.low + range.width; ++bit) {
        std::pair<uint64_t, uint64_t> netBit{range.descriptor, bit};
        auto canonical = stateLayout.connectivityCanonical.find(netBit);
        auto component =
            canonical == stateLayout.connectivityCanonical.end()
                ? stateLayout.connectivityComponents.end()
                : stateLayout.connectivityComponents.find(canonical->second);
        SmallVector<std::pair<uint64_t, uint64_t>, 1> members{netBit};
        if (component != stateLayout.connectivityComponents.end()) {
          members.clear();
          for (const analysis::NetBit &member : component->second)
            members.push_back({member.net, member.offset});
        }
        for (auto [net, memberBit] : members) {
          auto offset = stateLayout.netOffsets.find(net);
          if (offset == stateLayout.netOffsets.end())
            unknown = true;
          else
            bits.push_back({offset->second + memberBit, 1});
        }
      }
    }
    if (unknown)
      bits.assign({{0, stateLayout.bitCount}});
    llvm::sort(bits);
    std::optional<std::pair<uint64_t, uint64_t>> pending;
    for (auto [offset, width] : bits) {
      if (pending && offset <= pending->first + pending->second) {
        pending->second =
            std::max(pending->first + pending->second, offset + width) -
            pending->first;
        continue;
      }
      if (pending)
        exposures.push_back({pending->first, pending->second, bytecode});
      pending = {offset, width};
    }
    if (pending)
      exposures.push_back({pending->first, pending->second, bytecode});
  }
  llvm::sort(exposures);
  llvm::DenseMap<uint64_t, const NativeStateLayout::Driver *> drivers;
  for (const auto &driver : stateLayout.driverLayouts)
    drivers[driver.id] = &driver;
  SmallVector<std::array<uint64_t, 5>> sites;
  for (auto [site, flags] : llvm::zip(table->sites, siteFlags)) {
    const NativeStateLayout::Driver *driver = drivers.lookup(site.driver);
    if (!driver)
      return design.emitOpError("VPI-writable gate output driver ")
             << site.driver << " has no state layout";
    auto first = llvm::lower_bound(
        functions, site.codeUnit,
        [](const auto &function, uint64_t gate) { return function[0] < gate; });
    if (first == functions.end() || (*first)[0] != site.codeUnit)
      return design.emitOpError("VPI-writable gate ")
             << site.codeUnit << " has no bytecode body that drives its output";
    sites.push_back(
        {driver->offset, driver->width, site.codeUnit, site.component, flags});
  }
  static_assert(TALOS_RT_VPI_GATE_SITE_WORDS == 5 &&
                    TALOS_RT_VPI_GATE_FUNCTION_WORDS == 2 &&
                    TALOS_RT_VPI_GATE_EXPOSURE_WORDS == 4,
                "gate tables are {offset, width, code unit, component, flags}, "
                "{code unit, function} and {offset, width, function, reach}");
  SmallVector<uint64_t> siteWords, functionWords, exposureWords;
  for (const auto &site : sites)
    llvm::append_range(siteWords, site);
  for (const auto &function : functions)
    llvm::append_range(functionWords, function);
  // Each exposure record also holds the furthest end of the records up to
  // it, so the runtime finds those overlapping a watch with one search.
  uint64_t reach = 0;
  for (const auto &[offset, width, function] : exposures) {
    reach = std::max(reach, offset + width);
    llvm::append_range(exposureWords,
                       ArrayRef<uint64_t>{offset, width, function, reach});
  }
  OpBuilder builder(module.getContext());
  builder.setInsertionPointToStart(module.getBody());
  createI64Table(builder, design.getLoc(), vpiGateSitesGlobalName, siteWords);
  createI64Table(builder, design.getLoc(), vpiGateFunctionsGlobalName,
                 functionWords);
  if (!exposureWords.empty())
    createI64Table(builder, design.getLoc(), vpiGateExposuresGlobalName,
                   exposureWords);
  return success();
}

LogicalResult materializeVPIDelayCells(ModuleOp module,
                                       const NativeStateLayout &stateLayout) {
  if (module.lookupSymbol(vpiDelayCellsGlobalName))
    return success();
  sim::SimDesignOp design;
  for (auto candidate : module.getOps<sim::SimDesignOp>())
    design = candidate;
  if (!design)
    return success();
  FailureOr<sim::VPIDelayCellTable> table = sim::buildVPIDelayCellTable(design);
  if (failed(table))
    return failure();
  if (failed(materializeVPIGateSites(module, design, stateLayout)))
    return failure();
  if (table->cells.empty())
    return success();
  SmallVector<uint64_t> cellBits;
  for (uint64_t cell : table->cells) {
    auto offset = stateLayout.storageOffsets.find(cell);
    if (offset == stateLayout.storageOffsets.end())
      return design.emitOpError("VPI delay cell ")
             << cell << " has no state layout";
    cellBits.push_back(offset->second);
  }
  OpBuilder builder(module.getContext());
  builder.setInsertionPointToStart(module.getBody());
  createI64Table(builder, design.getLoc(), vpiDelayCellsGlobalName, cellBits);
  createI64Table(builder, design.getLoc(), vpiDelayCellOwnersGlobalName,
                 table->owners);
  return success();
}

void assignUnknownSummary(ModuleOp module, NativeStateLayout &layout) {
  layout.unknownSummaryBits.clear();
  layout.unknownSummaryRoots.clear();
  layout.unknownSummaryPatterns.clear();
  layout.unknownSummaryGates = 0;
  layout.steadyUnknown.clear();
  if (native::get<native::TwoState>(module))
    return;
  sim::forEachDesignOp(module, [&](sim::SimStorageDeclOp storage) {
    auto ranges = sim::get<sim::metadata::SteadyUnknown>(storage);
    auto handle = layout.storage.find(storage.getId());
    talos_rt_stable_handle_v1 decoded{};
    if (!ranges || handle == layout.storage.end() ||
        !talos_rt_stable_handle_decode(handle->second, &decoded))
      return;
    auto &pattern = layout.steadyUnknown[decoded.id];
    for (size_t index = 0; index + 1 < size_t(ranges.size()); index += 2)
      pattern.push_back({uint64_t(ranges[index]), uint64_t(ranges[index + 1])});
  });
  // One summary bit per four-state root a known.roots gate tests, numbered by
  // first test. A two-state root cannot hold x or z and needs none (IEEE
  // 1800-2023 6.11.2). A reference without a fixed whole root gets none; its
  // gate never holds, so the four-state body, exact for x and z, runs (6.3.1).
  // Each gate gets its own backoff state and records the summary words it
  // tests, which its lowering reads.
  llvm::DenseMap<uint32_t, bool> fourState;
  for (const auto &bound : layout.bounds)
    fourState[bound.handleID] = bound.fourState;
  Builder builder(module.getContext());
  module.walk([&](schedule::NativeKnownRootsOp gate) {
    schedule::set<schedule::Field::NativeKnownGate>(
        gate, builder.getI64IntegerAttr(layout.unknownSummaryGates++));
    std::map<uint64_t, uint64_t> words;
    bool tracked = true;
    for (Value reference : gate.getReferences()) {
      auto storage = reference.getDefiningOp<sim::SimContextStorageOp>();
      auto handle =
          storage ? layout.storage.find(storage.getId()) : layout.storage.end();
      talos_rt_stable_handle_v1 decoded{};
      if (handle == layout.storage.end() ||
          !talos_rt_stable_handle_decode(handle->second, &decoded) ||
          decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC) {
        tracked = false;
        continue;
      }
      tracked &= decoded.offset == 0;
      // A root without a layout bound has no known value domain: fail closed
      // instead of assuming it cannot hold x or z (IEEE 1800-2023 6.3.1).
      auto domain = fourState.find(decoded.id);
      if (domain == fourState.end()) {
        tracked = false;
        continue;
      }
      if (!domain->second) {
        layout.unknownSummaryBits.try_emplace(decoded.id,
                                              NativeStateLayout::twoStateRoot);
        continue;
      }
      auto [bit, inserted] = layout.unknownSummaryBits.try_emplace(
          decoded.id, layout.unknownSummaryRoots.size());
      if (inserted)
        layout.unknownSummaryRoots.push_back(decoded.id);
      if (bit->second != NativeStateLayout::twoStateRoot)
        words[bit->second / 64] |= uint64_t{1} << (bit->second % 64);
    }
    if (!tracked) {
      schedule::remove<schedule::Field::NativeKnownSummaryWords>(gate);
      return;
    }
    SmallVector<int64_t> pairs;
    for (auto [word, mask] : words)
      llvm::append_range(pairs,
                         ArrayRef<int64_t>{int64_t(word), int64_t(mask)});
    schedule::set<schedule::Field::NativeKnownSummaryWords>(
        gate, builder.getDenseI64ArrayAttr(pairs));
  });
  // Patterns hold absolute plane ranges, clipped to their root.
  llvm::DenseMap<uint32_t, const NativeStateLayout::Bound *> bounds;
  for (const auto &bound : layout.bounds)
    bounds[bound.handleID] = &bound;
  for (uint32_t handle : layout.unknownSummaryRoots) {
    auto &pattern = layout.unknownSummaryPatterns.emplace_back();
    const NativeStateLayout::Bound *bound = bounds.lookup(handle);
    for (auto [low, width] : layout.steadyUnknown.lookup(handle))
      if (low < bound->width)
        llvm::append_range(
            pattern,
            ArrayRef<uint64_t>{bound->offset + low,
                               std::min<uint64_t>(width, bound->width - low)});
  }
  materializeUnknownSummary(module, layout);
}

// Lowering shares its address calculations with mixed-state designs. Once
// every producer is lowered, remove the implicit zero plane in one place.
// In particular, a derived unknown pointer must become null too: keeping a
// GEP of null would give the runtime a non-null, invalid plane address.
void eliminateTwoStateUnknownPlane(ModuleOp module) {
  bool twoState = static_cast<bool>(native::get<native::TwoState>(module));
  // The unknown plane and the X/Z words of the fixed NBA capture slots.
  // Functions address the plane through typed state operations; global
  // initializers, like the schedule plan's and the slot tables, take an
  // address as a constant, which becomes null with the global. The slot marks
  // have no reader after this point.
  SmallVector<LLVM::GlobalOp> globals;
  llvm::DenseSet<StringRef> names;
  for (auto global : module.getOps<LLVM::GlobalOp>()) {
    auto slot = schedule::get<schedule::Field::NbaSlot>(global);
    if (slot)
      schedule::remove<schedule::Field::NbaSlot>(global);
    if (twoState &&
        (global.getSymName() ==
             schedule::getStatePlaneGlobalName(schedule::StatePlane::Unknown) ||
         (slot && slot.getField() == schedule::NBASlotField::Unknown))) {
      globals.push_back(global);
      names.insert(global.getSymName());
    }
  }
  if (!twoState)
    return;
  // The X/Z planes: the canonical unknown plane, and the unknown plane of
  // the retained continuous contributions, which is all zero too.
  auto unknownPlane = [](schedule::StatePlane plane) {
    return plane == schedule::StatePlane::Unknown ||
           plane == schedule::StatePlane::ContributionUnknown;
  };
  llvm::DenseSet<Value> pointers;
  SmallVector<Value> worklist;
  module.walk([&](Operation *operation) {
    // The plane's base and the addresses of its windows.
    auto plane = dyn_cast<schedule::NativeStateAddressOp>(operation);
    auto window = dyn_cast<schedule::NativeStateWindowAddressOp>(operation);
    if ((plane && unknownPlane(plane.getPlane())) ||
        (window && unknownPlane(window.getPlane()))) {
      pointers.insert(operation->getResult(0));
      worklist.push_back(operation->getResult(0));
      return;
    }
    auto address = dyn_cast<LLVM::AddressOfOp>(operation);
    if (address && names.contains(address.getGlobalName())) {
      pointers.insert(address.getResult());
      worklist.push_back(address.getResult());
    }
  });
  for (size_t i = 0; i != worklist.size(); ++i)
    for (Operation *user : worklist[i].getUsers())
      if (isa<LLVM::GEPOp, LLVM::BitcastOp>(user) &&
          pointers.insert(user->getResult(0)).second)
        worklist.push_back(user->getResult(0));
  SmallVector<Operation *> erase;
  module.walk([&](Operation *op) {
    OpBuilder builder(op);
    // The unknown plane is all zero: its reads are zero, its writes vanish.
    if (auto load = dyn_cast<schedule::NativeStateLoadOp>(op)) {
      if (unknownPlane(load.getPlane())) {
        load.getResult().replaceAllUsesWith(
            LLVM::ZeroOp::create(builder, op->getLoc(), load.getType()));
        erase.push_back(op);
      }
    } else if (auto store = dyn_cast<schedule::NativeStateStoreOp>(op)) {
      if (unknownPlane(store.getPlane()))
        erase.push_back(op);
    } else if (auto load = dyn_cast<schedule::NativeNBAAccumulatorLoadOp>(op)) {
      // A two-state record has no X/Z field: staged data is known.
      if (load.getField() == schedule::NBAAccumulatorField::Unknown) {
        load.getResult().replaceAllUsesWith(
            LLVM::ZeroOp::create(builder, op->getLoc(), load.getType()));
        erase.push_back(op);
      }
    } else if (auto store =
                   dyn_cast<schedule::NativeNBAAccumulatorStoreOp>(op)) {
      if (store.getField() == schedule::NBAAccumulatorField::Unknown)
        erase.push_back(op);
    } else if (auto load = dyn_cast<LLVM::LoadOp>(op)) {
      if (pointers.contains(load.getAddr())) {
        load.getResult().replaceAllUsesWith(
            LLVM::ZeroOp::create(builder, op->getLoc(), load.getType()));
        erase.push_back(op);
      }
    } else if (auto store = dyn_cast<LLVM::StoreOp>(op)) {
      if (pointers.contains(store.getAddr()))
        erase.push_back(op);
    } else if (auto copy = dyn_cast<LLVM::MemcpyOp>(op)) {
      if (pointers.contains(copy.getDst())) {
        erase.push_back(op);
      } else if (pointers.contains(copy.getSrc())) {
        LLVM::MemsetOp::create(
            builder, op->getLoc(), copy.getDst(),
            LLVM::ZeroOp::create(builder, op->getLoc(), builder.getI8Type()),
            copy.getLen(), copy.getIsVolatile());
        erase.push_back(op);
      }
    } else if (auto set = dyn_cast<LLVM::MemsetOp>(op)) {
      if (pointers.contains(set.getDst()))
        erase.push_back(op);
    }
  });
  for (Operation *op : erase)
    op->erase();
  for (Value pointer : llvm::reverse(worklist)) {
    Operation *op = pointer.getDefiningOp();
    OpBuilder builder(op);
    pointer.replaceAllUsesWith(
        LLVM::ZeroOp::create(builder, op->getLoc(), pointer.getType()));
    op->erase();
  }
  for (auto global : globals)
    global.erase();
}

void materializeUnknownSummary(ModuleOp module,
                               const NativeStateLayout &layout) {
  if (layout.unknownSummaryRoots.empty())
    return;
  OpBuilder builder = OpBuilder::atBlockBegin(module.getBody());
  Location location = module.getLoc();
  Type i64 = builder.getI64Type();
  auto global = [&](StringRef name, ArrayRef<uint64_t> words, bool constant) {
    auto tensor = RankedTensorType::get({int64_t(words.size())}, i64);
    LLVM::GlobalOp::create(builder, location,
                           LLVM::LLVMArrayType::get(i64, words.size()),
                           constant, LLVM::Linkage::Internal, name,
                           DenseIntElementsAttr::get(tensor, words), 8);
  };
  llvm::DenseMap<uint32_t, const NativeStateLayout::Bound *> bounds;
  for (const auto &bound : layout.bounds)
    bounds[bound.handleID] = &bound;
  // talos_rt_native_unknown_root_v1 records: offset, width and the
  // (first, count) slice of pattern ranges, packed little-endian.
  SmallVector<uint64_t> roots, patterns;
  for (auto [bit, handle] : llvm::enumerate(layout.unknownSummaryRoots)) {
    const NativeStateLayout::Bound *bound = bounds.lookup(handle);
    ArrayRef<uint64_t> ranges;
    if (bit < layout.unknownSummaryPatterns.size())
      ranges = layout.unknownSummaryPatterns[bit];
    uint64_t slice = patterns.size() / 2 | uint64_t(ranges.size() / 2) << 32;
    llvm::append_range(roots,
                       ArrayRef<uint64_t>{bound->offset, bound->width, slice});
    llvm::append_range(patterns, ranges);
  }
  // Until the generated code first tests a root, it may hold X/Z (IEEE
  // 1800-2023 6.8); the runtime confirms each bit when it binds the summary.
  uint64_t count = layout.unknownSummaryRoots.size();
  SmallVector<uint64_t> bits((count + 63) / 64, ~uint64_t{0});
  if (count % 64)
    bits.back() = (uint64_t{1} << (count % 64)) - 1;
  global(unknownSummaryName, bits, false);
  global(unknownSummaryRootsName, roots, true);
  // A zero-length array cannot be addressed; the runtime reads none of it.
  if (patterns.empty())
    patterns.assign(2, 0);
  global(unknownSummaryPatternsName, patterns, true);
  global(unknownSummaryBackoffName,
         SmallVector<uint64_t>(
             std::max<uint32_t>(layout.unknownSummaryGates, 1), 0),
         false);
  declareNativeRuntime(module,
                       NativeRuntimeEntry::NativeStateRefreshUnknownSummary);
  declareNativeRuntime(module, NativeRuntimeEntry::NativeStateMarkUnknown);
}

} // namespace talos::detail
