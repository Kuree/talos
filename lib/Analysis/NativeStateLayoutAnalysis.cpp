//===- NativeStateLayoutAnalysis.cpp - Stable native state layout -------===//

#include "talos/Analysis/NativeStateLayoutAnalysis.h"

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/StableHandle.h"

#include "mlir/IR/BuiltinOps.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/MathExtras.h"

#include <algorithm>
#include <limits>

using namespace mlir;

namespace talos::analysis {
namespace {

/// Storage roots wider than this are allocated after all other state. Such
/// roots are memories addressed through a computed index, so their own offset
/// adds no work; allocated in declaration order they would push the offsets
/// of later scalars past what a single move instruction can materialize.
constexpr uint64_t maximumLeadingRootBits = uint64_t(1) << 16;

uint64_t encodeStaticHandle(uint32_t id) {
  return talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_STATIC, id, 0);
}

} // namespace

std::optional<uint64_t> getNativeStaticDriverID(Value value) {
  while (value) {
    if (auto context = value.getDefiningOp<sim::SimContextDriverOp>())
      return context.getId();
    Operation *definition = value.getDefiningOp();
    if (auto extract = dyn_cast_or_null<sim::SimDriverExtractOp>(definition))
      value = extract.getInput();
    else if (auto extract =
                 dyn_cast_or_null<sim::SimDriverDynExtractOp>(definition))
      value = extract.getInput();
    else if (auto subelement =
                 dyn_cast_or_null<sim::SimDriverSubelementOp>(definition))
      value = subelement.getInput();
    else if (auto element =
                 dyn_cast_or_null<sim::SimDriverArrayElementOp>(definition))
      value = element.getInput();
    else
      break;
  }
  auto argument = dyn_cast<BlockArgument>(value);
  if (!argument)
    return std::nullopt;
  auto function = dyn_cast<sim::SimFuncOp>(argument.getOwner()->getParentOp());
  if (!function || argument.getOwner() != &function.getBody().front())
    return std::nullopt;
  auto descriptor = function.getArgAttrOfType<IntegerAttr>(
      argument.getArgNumber(), sim::metadata::DescriptorId::getNameStr());
  if (!descriptor || descriptor.getValue().isNegative() ||
      descriptor.getValue().getActiveBits() > 64)
    return std::nullopt;
  return descriptor.getValue().getZExtValue();
}

unsigned getSampledContainerBytes(Type type) {
  auto width = isa<FloatType>(type)
                   ? std::optional<unsigned>(type.getIntOrFloatBitWidth())
                   : sim::getPackedWidth(type);
  if (!width || !*width || *width > 64 ||
      getSimulationStorageBitWidth(type) != width)
    return 0;
  unsigned bytes = (*width + 7) / 8;
  return llvm::isPowerOf2_32(bytes) ? bytes : 0;
}

/// Reports that `second` also drives a bit of a uwire net that `first` drives.
/// The bit is one of `component`, or of the net of `second` if that is empty.
static void reportSecondUWireDriver(sim::SimDesignOp design, uint64_t first,
                                    uint64_t second,
                                    ArrayRef<NetBit> component) {
  sim::SimDriverDeclOp firstDriver, secondDriver;
  for (auto driver : design.getOps<sim::SimDriverDeclOp>()) {
    if (driver.getId() == first)
      firstDriver = driver;
    if (driver.getId() == second)
      secondDriver = driver;
  }
  // Name the net of the second driver, or else the uwire net it connects to.
  sim::SimNetDeclOp named;
  for (auto net : design.getOps<sim::SimNetDeclOp>()) {
    if (net.getResolutionKind() != sim::NetResolutionKind::UWire)
      continue;
    if (net.getId() == secondDriver.getNetId())
      named = net;
    else if (!named && llvm::any_of(component, [&](const NetBit &bit) {
               return bit.net == net.getId();
             }))
      named = net;
  }
  StringRef name =
      named ? named.getHierarchicalName().value_or("") : StringRef();
  InFlightDiagnostic error = emitError(secondDriver.getLoc())
                             << "'uwire' net '" << name
                             << "' cannot have multiple drivers";
  error.attachNote(firstDriver.getLoc()) << "also driven here";
}

FailureOr<NativeStateLayoutAnalysis>
NativeStateLayoutAnalysis::compute(ModuleOp module) {
  NativeStateLayoutAnalysis layout;
  DenseSet<uint64_t> initialXDrivers;
  uint32_t nextHandleID = 1;
  DenseMap<Operation *, uint64_t> sampleOffsets;
  if (auto order = native::get<native::SampledPlacement>(module)) {
    auto pairs = order.asArrayRef();
    if (pairs.size() % 2)
      return module.emitError(
                 "sampled placement requires resource/descriptor pairs"),
             failure();
    using Resource = schedule::ComputeResourceKind;
    DenseMap<std::pair<int64_t, int64_t>, size_t> requested;
    for (size_t i = 0; i < pairs.size(); i += 2)
      if (!requested.try_emplace(std::make_pair(pairs[i], pairs[i + 1]), i / 2)
               .second)
        return module.emitError("duplicate sampled placement root"), failure();
    SmallVector<std::pair<Operation *, Type>> roots(requested.size());
    module.walk([&](Operation *op) {
      auto assign = [&](Resource resource, uint64_t id, Type type) {
        auto found = requested.find(
            {static_cast<int64_t>(resource), static_cast<int64_t>(id)});
        if (found != requested.end())
          roots[found->second] = {op, type};
      };
      if (auto decl = dyn_cast<sim::SimStorageDeclOp>(op))
        assign(Resource::Storage, decl.getId(), decl.getType());
      else if (auto decl = dyn_cast<sim::SimNetDeclOp>(op))
        assign(Resource::Net, decl.getId(), decl.getType());
    });
    for (auto [op, type] : roots) {
      if (!op)
        return module.emitError(
                   "sampled placement names an unknown state root"),
               failure();
      uint64_t container = uint64_t{getSampledContainerBytes(type)} * 8;
      if (!container)
        return op->emitOpError("sampled placement needs plain packed storage "
                               "in a native container"),
               failure();
      uint64_t alignment = std::max<uint64_t>(
          container, sim::getProvenanceAlignment(type).value_or(1));
      if (layout.bitCount > UINT64_MAX - (alignment - 1))
        return op->emitOpError("sampled placement exceeds the state size"),
               failure();
      layout.bitCount = llvm::alignTo(layout.bitCount, alignment);
      if (container > UINT64_MAX - layout.bitCount)
        return op->emitOpError("sampled placement exceeds the state size"),
               failure();
      sampleOffsets[op] = layout.bitCount;
      layout.bitCount += container;
    }
  }
  auto allocate = [&](Operation *declaration, Type type, bool fourState,
                      uint64_t &offset, uint64_t &handle) -> LogicalResult {
    std::optional<unsigned> width = getSimulationStorageBitWidth(type);
    if (!width || *width == 0 || *width > INT32_MAX || nextHandleID == 0 ||
        nextHandleID > TALOS_RT_STABLE_HANDLE_MAX_STATIC_ID)
      return failure();
    SmallVector<uint64_t, 2> managedRootOffsets;
    SmallVector<sim::ManagedHandleSlot, 2> managedRootSlots;
    if (!sim::getManagedHandleSlots(type, managedRootSlots))
      return failure();
    for (const sim::ManagedHandleSlot &slot : managedRootSlots)
      managedRootOffsets.push_back(slot.bitOffset);
    // Give register-sized roots a native container, including its tail
    // padding. Logical handle bounds still exclude all padding.
    unsigned containerWidth =
        *width <= 64 ? getNativeRootContainerBits(*width) : 0;
    uint64_t alignment = containerWidth ? containerWidth : 8;
    if (auto elementAlignment = sim::getProvenanceAlignment(type))
      alignment = std::max(alignment, *elementAlignment);
    if (!managedRootOffsets.empty())
      alignment = 64;
    if (auto sampled = sampleOffsets.find(declaration);
        sampled != sampleOffsets.end()) {
      offset = sampled->second;
    } else {
      if (layout.bitCount >
          std::numeric_limits<uint64_t>::max() - (alignment - 1))
        return failure();
      layout.bitCount = llvm::alignTo(layout.bitCount, alignment);
      offset = layout.bitCount;
      uint64_t allocatedWidth = containerWidth ? containerWidth : *width;
      if (layout.bitCount >
          std::numeric_limits<uint64_t>::max() - allocatedWidth)
        return failure();
      layout.bitCount += allocatedWidth;
    }
    handle = encodeStaticHandle(nextHandleID);
    layout.bounds.push_back({nextHandleID++, offset, *width, fourState,
                             std::move(managedRootOffsets),
                             std::move(managedRootSlots), containerWidth, type,
                             /*initiallyUndriven=*/false, std::nullopt});
    return success();
  };
  auto allocateStorage = [&](sim::SimStorageDeclOp declaration) {
    uint64_t offset;
    uint64_t handle;
    if (failed(allocate(declaration, declaration.getType(),
                        containsFourStateLogic(declaration.getType()), offset,
                        handle))) {
      declaration.emitError("native storage must have a fixed packed width");
      return failure();
    }
    layout.bounds.back().initiallyUndriven =
        sim::has<sim::metadata::InitiallyUndriven>(declaration);
    if (auto initial = sim::get<sim::metadata::InitialValue>(declaration))
      layout.bounds.back().initialValue = initial.getValue();
    layout.storage[declaration.getId()] = handle;
    layout.storageOffsets[declaration.getId()] = offset;
    if (schedule::has<schedule::Field::ExchangeState>(declaration))
      layout.exchangeStates.insert(layout.bounds.back().handleID);
    return success();
  };
  SmallVector<sim::SimStorageDeclOp> trailingStorage;
  WalkResult walked = module.walk([&](Operation *operation) {
    if (auto declaration = dyn_cast<sim::SimStorageDeclOp>(operation)) {
      std::optional<unsigned> width =
          getSimulationStorageBitWidth(declaration.getType());
      if (width && *width > maximumLeadingRootBits) {
        trailingStorage.push_back(declaration);
        return WalkResult::advance();
      }
      if (failed(allocateStorage(declaration)))
        return WalkResult::interrupt();
    } else if (auto declaration = dyn_cast<sim::SimNetDeclOp>(operation)) {
      uint64_t offset;
      uint64_t handle;
      if (failed(allocate(declaration, declaration.getType(),
                          containsFourStateLogic(declaration.getType()), offset,
                          handle))) {
        declaration.emitError("native net must have a fixed packed width");
        return WalkResult::interrupt();
      }
      layout.nets[declaration.getId()] = handle;
      layout.netOffsets[declaration.getId()] = offset;
      unsigned netWidth = *getSimulationStorageBitWidth(declaration.getType());
      SmallVector<std::optional<std::array<uint64_t, 3>>> propagationDelays(
          netWidth);
      if (auto delays = declaration.getPropagationDelays()) {
        ArrayRef<int64_t> values = *delays;
        for (unsigned bit = 0; bit != netWidth; ++bit) {
          size_t index = values.size() == 3 ? 0 : size_t{bit} * 3;
          if (values[index] == -1)
            continue;
          uint64_t turnoffOrDecay =
              values[index + 2] == -1
                  ? std::numeric_limits<uint64_t>::max()
                  : static_cast<uint64_t>(values[index + 2]);
          propagationDelays[bit] = std::array<uint64_t, 3>{
              static_cast<uint64_t>(values[index]),
              static_cast<uint64_t>(values[index + 1]), turnoffOrDecay};
        }
      }
      layout.netLayouts.push_back(
          {declaration.getId(), nextHandleID - 1, offset, netWidth,
           containsFourStateLogic(declaration.getType()),
           declaration.getResolutionKind(),
           declaration.getResolutionKind() == sim::NetResolutionKind::TriReg
               ? std::optional<sim::Strength>(
                     declaration.getChargeStrength().value_or(
                         sim::Strength::Medium))
               : std::nullopt,
           sim::get<sim::metadata::DefaultTriregStrength>(declaration.getOperation())
               ? std::optional<uint32_t>(
                     sim::get<sim::metadata::DefaultTriregStrength>(
                         declaration.getOperation())
                         .getInt())
               : std::nullopt,
           propagationDelays});
    } else if (auto declaration = dyn_cast<sim::SimDriverDeclOp>(operation)) {
      auto found = layout.nets.find(declaration.getNetId());
      if (found == layout.nets.end()) {
        declaration.emitError("native driver references an unknown net");
        return WalkResult::interrupt();
      }
      uint64_t offset;
      uint64_t handle;
      std::optional<unsigned> width =
          getSimulationStorageBitWidth(declaration.getType());
      // Driver state always retains an unknown plane so it can represent Z
      // release even when the resolved destination is two-state.
      if (!width || failed(allocate(declaration, declaration.getType(), true,
                                    offset, handle))) {
        declaration.emitError("native driver must have a fixed packed width");
        return WalkResult::interrupt();
      }
      uint64_t drivenLow =
          declaration.getDrivenLowAttr()
              ? declaration.getDrivenLowAttr().getValue().getZExtValue()
              : 0;
      uint64_t drivenWidth =
          declaration.getDrivenWidthAttr()
              ? declaration.getDrivenWidthAttr().getValue().getZExtValue()
              : *width;
      if (drivenLow > *width || drivenWidth > *width - drivenLow) {
        declaration.emitError("native driver has an invalid driven range");
        return WalkResult::interrupt();
      }
      std::optional<uint64_t> strengthGroup;
      std::optional<unsigned> strengthBank;
      if (auto group = sim::get<sim::metadata::StrengthGroup>(declaration)) {
        if (group.getValue().isNegative() ||
            group.getValue().getActiveBits() > 64) {
          declaration.emitError("driver strength group is not unsigned");
          return WalkResult::interrupt();
        }
        strengthGroup = group.getValue().getZExtValue();
      }
      if (auto bank = sim::get<sim::metadata::StrengthBank>(declaration)) {
        if (bank.getValue().isNegative() ||
            bank.getValue().getActiveBits() > 1) {
          declaration.emitError("driver strength bank must be zero or one");
          return WalkResult::interrupt();
        }
        strengthBank = bank.getValue().getZExtValue();
      }
      if (strengthGroup.has_value() != strengthBank.has_value()) {
        declaration.emitError(
            "driver strength group and bank must appear together");
        return WalkResult::interrupt();
      }
      layout.drivers[declaration.getId()] = handle;
      layout.driverOffsets[declaration.getId()] = offset;
      layout.driverLayouts.push_back(
          {declaration.getId(), declaration.getNetId(), nextHandleID - 1,
           offset, *width, static_cast<unsigned>(drivenLow),
           static_cast<unsigned>(drivenWidth), declaration.getStrength0(),
           declaration.getStrength1(), false, strengthGroup, strengthBank});
    } else if (auto drive =
                   dyn_cast<sim::SimDriverDriveInertialPathOp>(operation)) {
      if (std::optional<uint64_t> id =
              getNativeStaticDriverID(drive.getDriver()))
        initialXDrivers.insert(*id);
    } else if (auto drive =
                   dyn_cast<sim::SimDriverDriveInertialPathStrengthPairOp>(
                       operation)) {
      if (std::optional<uint64_t> id =
              getNativeStaticDriverID(drive.getLowDriver()))
        initialXDrivers.insert(*id);
      if (std::optional<uint64_t> id =
              getNativeStaticDriverID(drive.getHighDriver()))
        initialXDrivers.insert(*id);
    } else if (isa<sim::SimDriverDriveChangedOp,
                   sim::SimDriverDriveDelayedNetOp>(operation) &&
               sim::has<sim::metadata::InitialDriverX>(operation)) {
      if (std::optional<uint64_t> id =
              getNativeStaticDriverID(operation->getOperand(0)))
        initialXDrivers.insert(*id);
    } else if (isa<sim::SimPassSwitchDeclOp>(operation)) {
      layout.hasPassSwitch = true;
    }
    return WalkResult::advance();
  });
  if (walked.wasInterrupted())
    return failure();
  for (sim::SimStorageDeclOp declaration : trailingStorage)
    if (failed(allocateStorage(declaration)))
      return failure();

  for (Driver &driver : layout.driverLayouts)
    driver.initialX = initialXDrivers.contains(driver.id);

  DenseMap<uint64_t, std::array<const Driver *, 2>> strengthGroups;
  for (const Driver &driver : layout.driverLayouts) {
    if (!driver.strengthGroup)
      continue;
    auto &banks = strengthGroups[*driver.strengthGroup];
    unsigned bank = *driver.strengthBank;
    if (banks[bank]) {
      module.emitError("driver strength group contains a duplicate bank");
      return failure();
    }
    banks[bank] = &driver;
  }
  for (const auto &entry : strengthGroups) {
    const Driver *low = entry.second[0];
    const Driver *high = entry.second[1];
    if (!low || !high || low->netId != high->netId ||
        low->width != high->width || low->drivenLow != high->drivenLow ||
        low->drivenWidth != high->drivenWidth ||
        low->strength1 != sim::Strength::HighZ ||
        high->strength0 != sim::Strength::HighZ) {
      module.emitError("driver strength group is not a complementary L/H pair");
      return failure();
    }
  }
  // The bytecode ABI marks only the high bank and identifies its low bank by
  // the immediately preceding record. Keep that compact representation
  // unambiguous for every layout accepted by this shared analysis.
  for (size_t index = 0; index != layout.driverLayouts.size(); ++index) {
    const Driver &driver = layout.driverLayouts[index];
    if (!driver.strengthBank)
      continue;
    bool adjacent = false;
    if (*driver.strengthBank == 0 && index + 1 < layout.driverLayouts.size()) {
      const Driver &next = layout.driverLayouts[index + 1];
      adjacent =
          next.strengthBank == 1 && next.strengthGroup == driver.strengthGroup;
    } else if (*driver.strengthBank == 1 && index != 0) {
      const Driver &previous = layout.driverLayouts[index - 1];
      adjacent = previous.strengthBank == 0 &&
                 previous.strengthGroup == driver.strengthGroup;
    }
    if (!adjacent) {
      module.emitError(
          "complementary driver strength banks must be adjacent low/high");
      return failure();
    }
  }

  SmallVector<sim::SimDesignOp> designs;
  sim::forEachDesignOp(
      module, [&](sim::SimDesignOp design) { designs.push_back(design); });
  if (designs.size() > 1) {
    module.emitError("native layout requires at most one simulation design");
    return failure();
  }
  if (!designs.empty()) {
    auto drivers = getIsolatedWireDriverTopology(designs.front());
    layout.isolatedSingleDriverNets = drivers->singleDriverNets;
    layout.isolatedPartitionedDriverNets = drivers->partitionedDriverNets;
    layout.isolatedSparseDriverRanges = drivers->sparseDriverRanges;
    layout.connectedExclusiveDriverRanges = drivers->connectedExclusiveRanges;
    NetConnectivityAnalysis connectivity(designs.front());
    DenseMap<uint64_t, SmallVector<std::optional<std::array<uint64_t, 3>>>>
        declaredDelays;
    DenseMap<uint64_t, sim::NetResolutionKind> declaredResolutions;
    DenseMap<uint64_t, Net *> netsByID;
    for (Net &net : layout.netLayouts) {
      declaredDelays[net.id] = net.propagationDelays;
      declaredResolutions[net.id] = net.resolution;
      netsByID[net.id] = &net;
    }
    for (NetBit bit : connectivity.getConnectedBits()) {
      ArrayRef<NetBit> component = connectivity.getComponent(bit);
      bool componentHasDelay = llvm::any_of(component, [&](NetBit member) {
        auto declaration = declaredDelays.find(member.net);
        return declaration != declaredDelays.end() &&
               member.offset < declaration->second.size() &&
               declaration->second[member.offset].has_value();
      });
      NetDominance dominance = connectivity.getDominance(bit);
      ArrayRef<NetBit> dominatingBits = connectivity.getDominatingBits(bit);
      if (componentHasDelay &&
          (dominance.kind == NetDominanceKind::Incomplete ||
           dominatingBits.empty())) {
        module.emitError()
            << (dominance.kind == NetDominanceKind::Incomplete
                    ? "delayed collapsed net is missing port-dominance "
                      "direction"
                    : "delayed collapsed net has ambiguous port dominance");
        return failure();
      }
      auto getDelay =
          [&](NetBit member) -> std::optional<std::array<uint64_t, 3>> {
        auto declaration = declaredDelays.find(member.net);
        return declaration != declaredDelays.end() &&
                       member.offset < declaration->second.size()
                   ? declaration->second[member.offset]
                   : std::nullopt;
      };
      if (componentHasDelay && llvm::any_of(dominatingBits, [&](NetBit member) {
            return getDelay(member) != getDelay(dominatingBits.front());
          })) {
        module.emitError(
            "delayed collapsed net has ambiguous dominating delays");
        return failure();
      }
      NetBit effective =
          dominatingBits.empty() ? dominance.bit : dominatingBits.front();
      auto dominating = declaredDelays.find(effective.net);
      auto net = netsByID.find(bit.net);
      if (net == netsByID.end() || bit.offset >= net->second->width)
        return failure();
      net->second->propagationDelays[bit.offset] =
          dominating != declaredDelays.end() &&
                  effective.offset < dominating->second.size()
              ? dominating->second[effective.offset]
              : std::nullopt;
    }

    DenseSet<std::pair<uint64_t, uint64_t>> checkedMixedComponents;
    for (NetBit bit : connectivity.getConnectedBits()) {
      ArrayRef<NetBit> component = connectivity.getComponent(bit);
      if (component.empty())
        continue;
      std::pair<uint64_t, uint64_t> canonical{component.front().net,
                                              component.front().offset};
      if (!checkedMixedComponents.insert(canonical).second)
        continue;
      auto category = [&](NetBit member) {
        sim::NetResolutionKind kind = declaredResolutions.lookup(member.net);
        return kind == sim::NetResolutionKind::Tri
                   ? sim::NetResolutionKind::Wire
                   : kind;
      };
      sim::NetResolutionKind first = category(component.front());
      bool mixed = llvm::any_of(
          component, [&](NetBit member) { return category(member) != first; });
      if (!mixed)
        continue;
      NetDominance dominance = connectivity.getDominance(bit);
      ArrayRef<NetBit> dominatingBits = connectivity.getDominatingBits(bit);
      if (dominance.kind == NetDominanceKind::Incomplete ||
          dominatingBits.empty()) {
        module.emitError()
            << (dominance.kind == NetDominanceKind::Incomplete
                    ? "mixed collapsed net is missing port-dominance direction"
                    : "mixed collapsed net has ambiguous port dominance");
        return failure();
      }
      sim::NetResolutionKind effective = category(dominatingBits.front());
      if (llvm::any_of(dominatingBits, [&](NetBit member) {
            return category(member) != effective;
          })) {
        module.emitError(
            "mixed collapsed net has ambiguous dominant resolution kinds");
        return failure();
      }
    }

    for (NetBit bit : connectivity.getConnectedBits()) {
      ArrayRef<NetBit> component = connectivity.getComponent(bit);
      if (component.size() <= 1)
        continue;
      std::pair<uint64_t, uint64_t> key{bit.net, bit.offset};
      std::pair<uint64_t, uint64_t> canonical{component.front().net,
                                              component.front().offset};
      layout.connectivityCanonical[key] = canonical;
      if (key == canonical) {
        llvm::append_range(layout.connectivityComponents[canonical], component);
        ArrayRef<NetBit> dominatingBits = connectivity.getDominatingBits(bit);
        NetBit effective =
            dominatingBits.empty() ? component.front() : dominatingBits.front();
        layout.connectivityResolutions[canonical] =
            declaredResolutions.lookup(effective.net);
      }
    }

    // IEEE 1800-2023 6.6.2: a uwire net has one driver.
    DenseMap<std::pair<uint64_t, uint64_t>, uint64_t> uwireDrivers;
    for (const Driver &driver : layout.driverLayouts) {
      if (driver.strengthBank == 1)
        continue;
      for (uint64_t bit = driver.drivenLow;
           bit != uint64_t{driver.drivenLow} + driver.drivenWidth; ++bit) {
        ArrayRef<NetBit> component =
            connectivity.getComponent({driver.netId, bit});
        NetBit canonical =
            component.empty() ? NetBit{driver.netId, bit} : component.front();
        sim::NetResolutionKind effective =
            declaredResolutions.lookup(driver.netId);
        auto resolution = layout.connectivityResolutions.find(
            {canonical.net, canonical.offset});
        if (resolution != layout.connectivityResolutions.end())
          effective = resolution->second;
        if (effective != sim::NetResolutionKind::UWire)
          continue;
        auto [first, inserted] = uwireDrivers.try_emplace(
            {canonical.net, canonical.offset}, driver.id);
        if (!inserted) {
          reportSecondUWireDriver(designs.front(), first->second, driver.id,
                                  component);
          return failure();
        }
      }
    }
  }
  if (layout.bitCount >= TALOS_RT_STABLE_HANDLE_STATIC_TAG) {
    module.emitError("native static state exceeds the handle address space");
    return failure();
  }
  // Keep one byte addressable so poison-free invalid-handle paths always have
  // a safe GEP base even for a design with no state.
  layout.bitCount = std::max<uint64_t>(layout.bitCount, 8);
  return layout;
}

} // namespace talos::analysis
