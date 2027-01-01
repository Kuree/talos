//===- PrepareNetsAndTimers.cpp - User nets, timers and event objects -----===//
//
// The design-level processes and helpers that no source statement owns: one
// resolution process per user-defined net (IEEE 1800-2023 6.6.7), the
// timer-skew helper of each timing-check coordinator, the monitor that
// publishes each delayed terminal of a negative timing check (31.9.1), a fresh
// synchronization object for each event slot in an unpacked array or
// structure (6.17), and the runtime delay evaluator of each net that has one.
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "ContainerElementDescriptor.h"
#include "Detail.h"
#include "PrepareCaptures.h"
#include "PrepareTopology.h"
#include "PrepareUnits.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/StringSwitch.h"

#include <functional>
#include <optional>

using namespace mlir;

namespace talos::simlowering {

bool isStatefulSystemCall(StringRef name) {
  return llvm::StringSwitch<bool>(name)
      // Random-number functions update the process RNG state.
      .Cases({"$random", "$urandom", "$urandom_range", "$srandom"}, true)
      .Cases({"$dist_uniform", "$dist_normal", "$dist_exponential"}, true)
      .Cases({"$dist_poisson", "$dist_chi_square", "$dist_t"}, true)
      .Case("$dist_erlang", true)
      // File operations either mutate a stream or produce external effects.
      .Cases({"$fopen", "$fclose", "$fflush", "$fgetc", "$fgets"}, true)
      .Cases({"$fread", "$fseek", "$rewind", "$ungetc", "$fscanf"}, true)
      .Cases({"$fwrite", "$fdisplay", "$fmonitor", "$fstrobe"}, true)
      .Case("$ferror", true)
      // These calls mutate simulator or design state independently of their
      // apparent expression result.
      .Cases({"$readmemb", "$readmemh", "$sreadmemb", "$sreadmemh",
              "$writememb", "$writememh", "$key", "$nokey"},
             true)
      .Cases({"$q_initialize", "$q_add", "$q_remove", "$q_full", "$q_exam"},
             true)
      .Cases({"$timeformat", "$system", "$stop", "$finish"}, true)
      .Cases({"$talos_matched_source", "$talos_matched_tick"}, true)
      .Cases({"$talos_free_random", "$talos_free_solve"}, true)
      .Cases({"$log", "$nolog", "$reset", "$reset_count", "$reset_value",
              "$input", "$scope", "$showscopes", "$showvars", "$list"},
             true)
      .Cases({"$dumpfile", "$dumpvars", "$dumpon", "$dumpoff"}, true)
      .Cases({"$dumpall", "$dumplimit", "$dumpflush"}, true)
      .Cases({"$display", "$write", "$monitor", "$strobe"}, true)
      .Cases({"$async$and$array", "$sync$and$array", "$async$and$plane",
              "$sync$and$plane"},
             true)
      .Cases({"$async$nand$array", "$sync$nand$array", "$async$nand$plane",
              "$sync$nand$plane"},
             true)
      .Cases({"$async$or$array", "$sync$or$array", "$async$or$plane",
              "$sync$or$plane"},
             true)
      .Cases({"$async$nor$array", "$sync$nor$array", "$async$nor$plane",
              "$sync$nor$plane"},
             true)
      .Cases({"$info", "$warning", "$error", "$fatal"}, true)
      .Default(false);
}

namespace {

/// The number of leading members of an aggregate that its default value
/// initializes: an unpacked union starts as its first member (IEEE 1800-2023
/// 7.3), and an uninitialized tagged union is undefined (11.9).
static unsigned getInitializedMemberCount(Type type) {
  unsigned count = sim::getAggregateNumElements(type);
  if (auto choice = dyn_cast<sim::UnpackedUnionType>(type))
    return choice.getIsTagged() ? 0 : std::min(count, 1u);
  return count;
}

/// Whether a fixed aggregate holds an event anywhere in its element
/// inventory. IEEE 1800-2023 6.17 gives every such element its own
/// synchronization object, which the root initializer materializes.
static bool typeContainsEvent(Type type) {
  if (isa<sim::EventType>(type))
    return true;
  // Every element of an array has the same type; a large memory array would
  // otherwise be inspected once per element.
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return typeContainsEvent(array.getElementType());
  if (!sim::isAggregateType(type))
    return false;
  unsigned count = getInitializedMemberCount(type);
  for (unsigned index = 0; index != count; ++index)
    if (!analysis::hasDeclaredMemberDefault(type, index) &&
        typeContainsEvent(sim::getAggregateElementType(type, index)))
      return true;
  return false;
}

} // namespace

void DesignPreparation::materializeNetsAndTimers() {
  // IEEE 1800-2023 6.6.7: a user-defined net is atomic, and a change to any
  // raw driver schedules evaluation of its optional resolution function in
  // Active (or Reactive for program-originated updates). Materialize one
  // compact continuous process per net. Ordinary packed nets never enter this
  // path, preserving their vectorized and bitwise resolver fast paths.
  {
    DenseMap<uint64_t, sim::SimNetDeclOp> netDeclarations;
    DenseMap<uint64_t, SmallVector<sim::SimDriverDeclOp>> netDrivers;
    for (sim::SimNetDeclOp net :
         design.getBody().front().getOps<sim::SimNetDeclOp>())
      netDeclarations[net.getId()] = net;
    for (sim::SimDriverDeclOp driver :
         design.getBody().front().getOps<sim::SimDriverDeclOp>())
      netDrivers[driver.getNetId()].push_back(driver);
    for (auto &[id, drivers] : netDrivers)
      llvm::sort(drivers,
                 [](sim::SimDriverDeclOp lhs, sim::SimDriverDeclOp rhs) {
                   return lhs.getId() < rhs.getId();
                 });

    // Port elaboration represents one physical net as several declarations
    // joined by bitwise connectivity runs. Resolution, however, belongs to
    // the complete user-net component. Collapse declarations here only for
    // generated user resolution; the ordinary packed-net topology remains
    // unchanged and keeps its optimized bitwise representation.
    DenseMap<uint64_t, uint64_t> componentParent;
    for (auto [id, declaration] : netDeclarations)
      componentParent[id] = id;
    std::function<uint64_t(uint64_t)> findComponent =
        [&](uint64_t id) -> uint64_t {
      uint64_t parent = componentParent.lookup(id);
      if (parent == id)
        return id;
      return componentParent[id] = findComponent(parent);
    };
    auto joinComponent = [&](uint64_t lhs, uint64_t rhs) {
      if (!netDeclarations.contains(lhs) || !netDeclarations.contains(rhs))
        return;
      uint64_t lhsRoot = findComponent(lhs);
      uint64_t rhsRoot = findComponent(rhs);
      if (lhsRoot != rhsRoot)
        componentParent[std::max(lhsRoot, rhsRoot)] =
            std::min(lhsRoot, rhsRoot);
    };
    for (sim::SimNetConnectDeclOp connection :
         design.getBody().front().getOps<sim::SimNetConnectDeclOp>())
      joinComponent(connection.getLhsNetId(), connection.getRhsNetId());
    DenseMap<uint64_t, SmallVector<uint64_t>> componentMembers;
    for (auto [id, declaration] : netDeclarations)
      componentMembers[findComponent(id)].push_back(id);
    for (auto &[root, members] : componentMembers)
      llvm::sort(members);

    llvm::DenseSet<uint64_t> reactiveDriverIDs;
    for (PreparedUnit &unit : units) {
      if (!unit.function ||
          unit.function.getHomeRegion() != sim::EventRegion::Reactive)
        continue;
      for (unsigned index = 1; index < unit.function.getNumArguments();
           ++index) {
        if (!isa<sim::DriverType>(unit.function.getArgumentTypes()[index]))
          continue;
        auto descriptor = unit.function.getArgAttrOfType<IntegerAttr>(
            index, sim::metadata::DescriptorId::getNameStr());
        if (descriptor)
          reactiveDriverIDs.insert(descriptor.getValue().getZExtValue());
      }
    }

    // A release must reveal the latest resolved value, even if the drivers
    // changed under force (6.6.7, 10.6.2). Keep that value in the same
    // contribution planes as a continuous assignment to a variable.
    llvm::DenseSet<uint64_t> released;
    if (llvm::any_of(netDeclarations, [](auto entry) {
          return sim::has<sim::metadata::UserDefinedNet>(entry.second);
        }))
      semanticRoot.walk([&](semantic::SVProceduralDeassignStatementOp op) {
        if (!op.getIsRelease())
          return;
        op.walk([&](Operation *target) {
          if (auto path = getStaticNamedPath(target)) {
            auto it = descriptors.find(*path);
            if (it != descriptors.end() &&
                it->second.kind == DescriptorInfo::Kind::Net)
              released.insert(it->second.id);
          }
        });
      });

    uint64_t generatedOrdinal = 0;
    SmallVector<PreparedUnit> generatedUnits;
    SmallVector<uint64_t> componentRoots;
    componentRoots.reserve(componentMembers.size());
    for (const auto &entry : componentMembers)
      componentRoots.push_back(entry.first);
    llvm::sort(componentRoots);
    for (uint64_t componentRoot : componentRoots) {
      SmallVector<uint64_t> &members = componentMembers[componentRoot];
      sim::SimNetDeclOp net;
      for (uint64_t member : members) {
        sim::SimNetDeclOp candidate = netDeclarations.lookup(member);
        if (sim::has<sim::metadata::UserDefinedNet>(candidate)) {
          net = candidate;
          break;
        }
      }
      if (!net)
        continue;
      SmallVector<sim::SimDriverDeclOp> componentDrivers;
      for (uint64_t member : members)
        llvm::append_range(componentDrivers, netDrivers[member]);
      llvm::sort(componentDrivers,
                 [](sim::SimDriverDeclOp lhs, sim::SimDriverDeclOp rhs) {
                   return lhs.getId() < rhs.getId();
                 });
      ArrayRef<sim::SimDriverDeclOp> drivers = componentDrivers;
      bool hasReactiveDriver = llvm::any_of(drivers, [&](auto driver) {
        return reactiveDriverIDs.contains(driver.getId());
      });
      bool hasActiveDriver = llvm::any_of(drivers, [&](auto driver) {
        return !reactiveDriverIDs.contains(driver.getId());
      });
      bool mixedDriverRegions = hasActiveDriver && hasReactiveDriver;
      sim::EventRegion primaryRegion = hasActiveDriver
                                           ? sim::EventRegion::Active
                                           : sim::EventRegion::Reactive;
      auto resolutionPath =
          sim::get<sim::metadata::ResolutionFunctionPath>(net);
      auto resolutionSymbol =
          sim::get<sim::metadata::ResolutionFunctionSymbol>(net);
      sim::SimFuncOp resolutionFunction;
      Operation *resolutionSource = nullptr;
      if (resolutionPath) {
        auto semantic =
            resolutionSymbol
                ? semanticSymbols.find(resolutionSymbol.getLeafReference())
                : semanticSymbols.end();
        resolutionSource =
            semantic == semanticSymbols.end() ? nullptr : semantic->second;
        auto resolutionSubroutine =
            dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(resolutionSource);
        if (resolutionSubroutine &&
            resolutionSubroutine.getDefaultLifetime() !=
                semantic::SVVariableLifetime::Automatic) {
          emitError(getSemanticLocation(resolutionSource))
              << "user-defined net resolution function '"
              << resolutionPath.getValue() << "' must be automatic";
          invalid = true;
          continue;
        }
        resolutionFunction = resolutionSource
                                 ? unitFunctions.lookup(resolutionSource)
                                 : sim::SimFuncOp{};
        if (!resolutionFunction) {
          net.emitError() << "user-defined net resolution function '"
                          << resolutionPath.getValue()
                          << "' has no executable code unit";
          invalid = true;
          continue;
        }
        semantic::SVFormalArgumentSymbolOp driverArgument;
        for (Operation *child : getChildren(resolutionSource))
          if (auto formal =
                  dyn_cast<semantic::SVFormalArgumentSymbolOp>(child)) {
            driverArgument = formal;
            break;
          }
        bool mutatesDriverArray = false;
        if (driverArgument) {
          StringAttr argumentSymbol = driverArgument.getSymNameAttr();
          resolutionFunction.walk([&](Operation *nested) {
            SymbolRefAttr reference;
            if (auto named =
                    dyn_cast<semantic::SVNamedValueExpressionOp>(nested))
              reference = named.getReferencedSymbol();
            else if (auto hierarchical =
                         dyn_cast<semantic::SVHierarchicalValueExpressionOp>(
                             nested))
              reference = hierarchical.getReferencedSymbol();
            if (!reference ||
                reference.getLeafReference() != argumentSymbol.getValue())
              return;
            if (isWrittenResolutionReference(nested)) {
              mutatesDriverArray = true;
              return;
            }
            auto call = nested->getParentOfType<semantic::SVCallExpressionOp>();
            if (call && call.getIsSystemCall() &&
                call.getCalleeName() == "delete")
              mutatesDriverArray = true;
          });
        }
        if (mutatesDriverArray) {
          emitError(getSemanticLocation(resolutionSource))
              << "user-defined net resolution function '"
              << resolutionPath.getValue()
              << "' writes or resizes its driver-value input array";
          invalid = true;
          continue;
        }
        auto written = unitWrittenCaptures.find(resolutionSource);
        // The drivers cannot contain class handles (6.6.7). Without a
        // handle from design storage, the resolver and its callees can
        // only update objects that they allocate themselves.
        auto readsObject = [&] {
          if (!preparedCaptures.virtualInterfaceReadMembers[resolutionSource]
                   .empty())
            return true;
          for (const auto &read : unitReadCaptures[resolutionSource]) {
            auto descriptor = descriptors.find(read.getKey());
            if (descriptor == descriptors.end() || !descriptor->second.type)
              return true;
            bool hasHandle = false;
            descriptor->second.type.walk(
                [&](sim::ClassHandleType) { hasHandle = true; });
            if (hasHandle)
              return true;
          }
          return false;
        };
        if (preparedCaptures.writesThroughHandle.contains(resolutionSource) &&
            readsObject()) {
          emitError(getSemanticLocation(resolutionSource))
              << "net resolution function '" << resolutionPath.getValue()
              << "' changes an external object";
          invalid = true;
          continue;
        }
        if (written != unitWrittenCaptures.end() && !written->second.empty()) {
          emitError(getSemanticLocation(resolutionSource))
              << "net resolution function '" << resolutionPath.getValue()
              << "' writes a variable outside the function";
          invalid = true;
          continue;
        }
        llvm::DenseSet<Operation *> visitedFunctions;
        std::function<bool(Operation *)> hasSemanticSideEffect =
            [&](Operation *source) {
              if (!source || !visitedFunctions.insert(source).second)
                return false;
              Operation *body = source;
              if (sim::SimFuncOp lowered = unitFunctions.lookup(source))
                body = lowered;
              bool sideEffect = false;
              body->walk([&](semantic::SVCallExpressionOp call) {
                if (sideEffect)
                  return;
                if (call.getIsSystemCall()) {
                  sideEffect = isStatefulSystemCall(call.getCalleeName());
                  return;
                }
                Operation *target = resolveDirectCallee(call);
                auto subroutine =
                    dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(target);
                if (!subroutine) {
                  // An unresolved user call cannot be proven side-effect-free.
                  sideEffect = true;
                  return;
                }
                if (subroutine.getIsDpiImport().value_or(false)) {
                  sideEffect = !subroutine.getIsPure().value_or(false);
                  return;
                }
                if (subroutine.getSubroutineKind() ==
                    semantic::SVSubroutineKind::Task) {
                  sideEffect = true;
                  return;
                }
                sideEffect = hasSemanticSideEffect(target);
              });
              return sideEffect;
            };
        if (hasSemanticSideEffect(resolutionSource)) {
          emitError(getSemanticLocation(resolutionSource))
              << "user-defined net resolution function '"
              << resolutionPath.getValue()
              << "' has a stateful or externally visible side effect";
          invalid = true;
          continue;
        }
      } else if (drivers.size() > 1) {
        net.emitError() << "unresolved user-defined net has multiple drivers";
        invalid = true;
        continue;
      }
      bool retain =
          enableVPITimingWrites || llvm::any_of(members, [&](uint64_t id) {
            return released.contains(id);
          });
      if (retain) {
        // A release can precede the first resolution. An undriven net
        // without a resolver keeps this default for its lifetime (6.7.3).
        auto &root = rootInitializer.getBody().front();
        OpBuilder init = OpBuilder::atBlockEnd(&root);
        for (uint64_t member : members) {
          Value handle = sim::SimContextNetOp::create(
              init, net.getLoc(), sim::NetType::get(context, net.getType()),
              root.getArgument(0), member);
          Value initial = sim::SimNetReadOp::create(init, net.getLoc(),
                                                    net.getType(), handle);
          auto store =
              sim::SimNetWriteOp::create(init, net.getLoc(), handle, initial);
          sim::mark<sim::metadata::ContinuousStore>(store);
        }
      }
      if (!resolutionFunction && drivers.empty())
        continue;
      for (uint64_t member : members)
        sim::remove<sim::metadata::ResolutionFunctionSymbol>(
            netDeclarations.lookup(member));

      llvm::DenseSet<uint64_t> rawDriverIDs;
      for (sim::SimDriverDeclOp driver : drivers)
        rawDriverIDs.insert(driver.getId());
      for (PreparedUnit &unit : units)
        for (unsigned index = 1; index < unit.function.getNumArguments();
             ++index) {
          auto descriptor = unit.function.getArgAttrOfType<IntegerAttr>(
              index, sim::metadata::DescriptorId::getNameStr());
          if (isa<sim::DriverType>(unit.function.getArgumentTypes()[index]) &&
              descriptor &&
              rawDriverIDs.contains(descriptor.getValue().getZExtValue()))
            unit.function.setArgAttr(index,
                                     sim::metadata::UserNetDriver::getNameStr(),
                                     builder.getUnitAttr());
        }

      std::string hierarchy =
          (net.getHierarchicalName().value_or(StringRef{"$user_net"}) +
           (mixedDriverRegions ? ".$resolution.active" : ".$resolution"))
              .str();
      uint64_t codeUnitID = stableCodeUnitID(hierarchy);
      if (llvm::any_of(units,
                       [&](const PreparedUnit &unit) {
                         return unit.id == codeUnitID;
                       }) ||
          codeUnitID == rootCodeUnitID) {
        net.emitError() << "stable code-unit ID collision for '" << hierarchy
                        << "'";
        invalid = true;
        continue;
      }
      std::string symbol =
          (Twine("__talos_user_net_resolver_") + Twine(generatedOrdinal++))
              .str();
      sim::SimCodeUnitDeclOp::create(
          builder, net.getLoc(), codeUnitID, net.getScopeId(),
          sim::EntryKind::Continuous, builder.getStringAttr(hierarchy),
          builder.getStringAttr("user-defined net resolution"), UnitAttr{});

      SmallVector<Type> inputTypes{sim::ContextType::get(context)};
      SmallVector<DictionaryAttr> argumentAttrs{
          captureMetadata(builder, sim::CaptureKind::Context)};
      for (uint64_t member : members) {
        sim::SimNetDeclOp memberNet = netDeclarations.lookup(member);
        if (memberNet.getType() != net.getType()) {
          memberNet.emitError()
              << "connected user-defined net component has incompatible "
                 "member type "
              << memberNet.getType() << "; expected " << net.getType();
          invalid = true;
          break;
        }
        inputTypes.push_back(sim::NetType::get(context, net.getType()));
        argumentAttrs.push_back(
            captureMetadata(builder, sim::CaptureKind::Net, member));
      }
      if (invalid)
        continue;
      for (sim::SimDriverDeclOp driver : drivers) {
        inputTypes.push_back(sim::DriverType::get(context, net.getType()));
        NamedAttrList attrs(
            captureMetadata(builder, sim::CaptureKind::Driver, driver.getId()));
        attrs.set(sim::metadata::UserNetDriver::getNameStr(),
                  builder.getUnitAttr());
        argumentAttrs.push_back(attrs.getDictionary(context));
      }
      SmallVector<NamedAttribute> functionAttrs{
          builder.getNamedAttr("code_unit_id",
                               builder.getI64IntegerAttr(codeUnitID)),
          builder.getNamedAttr(
              "home_region", sim::EventRegionAttr::get(context, primaryRegion)),
          builder.getNamedAttr("domain",
                               sim::ExecutionDomainAttr::get(
                                   context, sim::ExecutionDomain::Design)),
          sim::named<sim::metadata::HierarchicalName>(
              builder.getStringAttr(hierarchy)),
          sim::named<sim::metadata::Lowered>(builder.getUnitAttr())};
      auto resolver = sim::SimFuncOp::create(
          builder, net.getLoc(), symbol,
          FunctionType::get(context, inputTypes, TypeRange{}),
          sim::EntryKind::Continuous, functionAttrs, argumentAttrs);
      Block *entry = &resolver.getBody().front();
      Block *loop = new Block;
      resolver.getBody().push_back(loop);
      OpBuilder entryBuilder = OpBuilder::atBlockEnd(entry);
      Value contributionArray;
      if (resolutionFunction) {
        Type arrayType = sim::DynamicArrayType::get(context, net.getType());
        FailureOr<ContainerElementDescriptor> descriptor =
            describeContainerElement(net.getType(), net.getLoc());
        if (failed(descriptor)) {
          invalid = true;
          resolver.erase();
          continue;
        }
        Value size = arith::ConstantOp::create(
            entryBuilder, net.getLoc(), entryBuilder.getI64Type(),
            entryBuilder.getI64IntegerAttr(drivers.size()));
        contributionArray = sim::SimContainerCreateOp::create(
            entryBuilder, net.getLoc(), arrayType, size, descriptor->typeID,
            static_cast<sim::ElementKind>(descriptor->kind),
            static_cast<sim::ElementFlags>(descriptor->flags),
            descriptor->valueSize, descriptor->alignment, descriptor->bitWidth,
            entryBuilder.getDenseI64ArrayAttr(descriptor->traceOffsets),
            entryBuilder.getDenseI32ArrayAttr(descriptor->traceKinds),
            static_cast<sim::ContainerKind>(TALOS_RT_CONTAINER_DYNAMIC_ARRAY),
            uint64_t{0});
      }
      cf::BranchOp::create(entryBuilder, net.getLoc(), loop);
      OpBuilder resolverBuilder = OpBuilder::atBlockBegin(loop);
      Value runtimeContext = entry->getArgument(0);
      SmallVector<Value> netHandles;
      for (unsigned index = 0; index != members.size(); ++index)
        netHandles.push_back(entry->getArgument(index + 1));
      SmallVector<Value> driverHandles;
      SmallVector<Value> contributions;
      for (unsigned index = 0; index != drivers.size(); ++index) {
        Value handle = entry->getArgument(index + 1 + members.size());
        bool reactive =
            reactiveDriverIDs.contains(componentDrivers[index].getId());
        if ((primaryRegion == sim::EventRegion::Reactive) == reactive)
          driverHandles.push_back(handle);
        contributions.push_back(sim::SimDriverReadOp::create(
            resolverBuilder, net.getLoc(), net.getType(), handle));
      }

      Value resolved;
      if (!resolutionFunction) {
        resolved = contributions.front();
      } else {
        for (auto [index, contribution] : llvm::enumerate(contributions)) {
          Value ordinal = arith::ConstantOp::create(
              resolverBuilder, net.getLoc(), resolverBuilder.getI64Type(),
              resolverBuilder.getI64IntegerAttr(index));
          sim::SimContainerWriteOp::create(resolverBuilder, net.getLoc(),
                                           contributionArray, ordinal,
                                           contribution);
        }
        SmallVector<Value> operands{runtimeContext, contributionArray};
        // Resolution functions are required to be automatic and side-effect
        // free. Constant-free functions therefore need no additional state;
        // accept direct descriptor captures as well so legal package reads do
        // not force a runtime callback ABI.
        for (unsigned index = 2; index < resolutionFunction.getNumArguments();
             ++index) {
          DictionaryAttr attrs = resolutionFunction.getArgAttrDict(index);
          auto kind = dyn_cast_or_null<sim::CaptureKindAttr>(
              attrs ? attrs.get(sim::metadata::CaptureKind::getNameStr())
                    : Attribute{});
          auto descriptorID =
              attrs ? attrs.getAs<IntegerAttr>(
                          sim::metadata::DescriptorId::getNameStr())
                    : IntegerAttr{};
          if (!kind || !descriptorID) {
            resolutionFunction.emitError()
                << "resolution-function capture #" << index
                << " is not a materializable descriptor";
            invalid = true;
            break;
          }
          uint64_t capturedID = descriptorID.getValue().getZExtValue();
          Type capturedType = resolutionFunction.getArgumentTypes()[index];
          Value capture;
          switch (kind.getValue()) {
          case sim::CaptureKind::Storage:
            capture = sim::SimContextStorageOp::create(
                resolverBuilder, net.getLoc(), capturedType, runtimeContext,
                resolverBuilder.getI64IntegerAttr(capturedID));
            break;
          case sim::CaptureKind::Net:
            capture = sim::SimContextNetOp::create(
                resolverBuilder, net.getLoc(), capturedType, runtimeContext,
                resolverBuilder.getI64IntegerAttr(capturedID));
            break;
          case sim::CaptureKind::Driver:
            capture = sim::SimContextDriverOp::create(
                resolverBuilder, net.getLoc(), capturedType, runtimeContext,
                resolverBuilder.getI64IntegerAttr(capturedID));
            break;
          case sim::CaptureKind::Event:
            capture = sim::SimContextEventOp::create(
                resolverBuilder, net.getLoc(), capturedType, runtimeContext,
                resolverBuilder.getI64IntegerAttr(capturedID));
            break;
          case sim::CaptureKind::Context:
          case sim::CaptureKind::Formal:
          case sim::CaptureKind::Value:
            resolutionFunction.emitError()
                << "resolution-function capture #" << index
                << " has an unsupported binding kind";
            invalid = true;
            break;
          }
          if (capture)
            operands.push_back(capture);
        }
        if (invalid) {
          resolver.erase();
          continue;
        }
        auto call = sim::SimCallOp::create(
            resolverBuilder, net.getLoc(), TypeRange{net.getType()},
            FlatSymbolRefAttr::get(context, resolutionFunction.getSymName()),
            operands, ArrayAttr{}, ArrayAttr{});
        if (preserveVPIMethodBindings)
          sim::set<sim::metadata::VpiResolutionNet>(
              call, resolverBuilder.getI64IntegerAttr(net.getId()));
        resolved = call.getResult(0);
      }
      for (Value netHandle : netHandles) {
        auto store = sim::SimNetWriteOp::create(resolverBuilder, net.getLoc(),
                                                netHandle, resolved);
        if (retain)
          sim::mark<sim::metadata::ContinuousStore>(store);
      }
      if (driverHandles.empty()) {
        sim::SimReturnOp::create(resolverBuilder, net.getLoc(), ValueRange{});
      } else if (driverHandles.size() == 1) {
        sim::SimSuspendChangeOp::create(
            resolverBuilder, net.getLoc(), driverHandles.front(), ValueRange{},
            schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, loop);
      } else {
        SmallVector<int32_t> edges(driverHandles.size(),
                                   static_cast<int32_t>(sim::EdgeKind::Change));
        sim::SimSuspendAnyOp::create(
            resolverBuilder, net.getLoc(), driverHandles,
            resolverBuilder.getDenseI32ArrayAttr(edges),
            schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, loop);
      }
      generatedUnits.push_back({semanticRoot, codeUnitID,
                                sim::EntryKind::Continuous, symbol, hierarchy,
                                resolver, ObserverResult::None});

      if (mixedDriverRegions) {
        std::string reactiveHierarchy =
            (net.getHierarchicalName().value_or(StringRef{"$user_net"}) +
             ".$resolution.reactive")
                .str();
        uint64_t reactiveCodeUnitID = stableCodeUnitID(reactiveHierarchy);
        if (reactiveCodeUnitID == rootCodeUnitID ||
            llvm::any_of(units,
                         [&](const PreparedUnit &unit) {
                           return unit.id == reactiveCodeUnitID;
                         }) ||
            llvm::any_of(generatedUnits, [&](const PreparedUnit &unit) {
              return unit.id == reactiveCodeUnitID;
            })) {
          net.emitError() << "stable code-unit ID collision for '"
                          << reactiveHierarchy << "'";
          invalid = true;
          continue;
        }

        auto reactiveResolver = cast<sim::SimFuncOp>(builder.clone(*resolver));
        std::string reactiveSymbol =
            (Twine("__talos_user_net_resolver_") + Twine(generatedOrdinal++))
                .str();
        reactiveResolver.setSymName(reactiveSymbol);
        reactiveResolver->setAttr(
            "code_unit_id", builder.getI64IntegerAttr(reactiveCodeUnitID));
        reactiveResolver->setAttr(
            "home_region",
            sim::EventRegionAttr::get(context, sim::EventRegion::Reactive));
        sim::set<sim::metadata::HierarchicalName>(
            reactiveResolver, builder.getStringAttr(reactiveHierarchy));
        sim::SimCodeUnitDeclOp::create(
            builder, net.getLoc(), reactiveCodeUnitID, net.getScopeId(),
            sim::EntryKind::Continuous,
            builder.getStringAttr(reactiveHierarchy),
            builder.getStringAttr("user-defined net resolution"), UnitAttr{});

        Block *reactiveLoop = &reactiveResolver.getBody().back();
        if (reactiveLoop->empty()) {
          reactiveResolver.emitError()
              << "cloned reactive resolver has no suspension";
          invalid = true;
          continue;
        }
        reactiveLoop->back().erase();
        SmallVector<Value> reactiveHandles;
        Block &reactiveEntry = reactiveResolver.getBody().front();
        for (unsigned index = 0; index != drivers.size(); ++index)
          if (reactiveDriverIDs.contains(componentDrivers[index].getId()))
            reactiveHandles.push_back(
                reactiveEntry.getArgument(index + 1 + members.size()));
        OpBuilder reactiveBuilder = OpBuilder::atBlockEnd(reactiveLoop);
        if (reactiveHandles.size() == 1) {
          sim::SimSuspendChangeOp::create(reactiveBuilder, net.getLoc(),
                                          reactiveHandles.front(), ValueRange{},
                                          schedule::ContinuationSiteAttr{},
                                          sim::EventRegionAttr{}, reactiveLoop);
        } else {
          SmallVector<int32_t> edges(
              reactiveHandles.size(),
              static_cast<int32_t>(sim::EdgeKind::Change));
          sim::SimSuspendAnyOp::create(
              reactiveBuilder, net.getLoc(), reactiveHandles,
              reactiveBuilder.getDenseI32ArrayAttr(edges),
              schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{},
              reactiveLoop);
        }
        generatedUnits.push_back({semanticRoot, reactiveCodeUnitID,
                                  sim::EntryKind::Continuous, reactiveSymbol,
                                  reactiveHierarchy, reactiveResolver,
                                  ObserverResult::None});
      }
    }
    llvm::append_range(units, generatedUnits);
  }
  if (invalid)
    return abort();

  // Timer-skew helpers are sibling code units, so inventory and materialize
  // them here in the serial module pass. The nested per-function lowering is
  // deliberately limited to its own body and may only consume these frozen
  // symbols (MLIR pass isolation and symbol-table mutation rules).
  {
    llvm::StringSet<> functionSymbols;
    llvm::DenseSet<uint64_t> codeUnitIDs;
    for (sim::SimFuncOp function :
         design.getBody().front().getOps<sim::SimFuncOp>()) {
      if (!functionSymbols.insert(function.getSymName()).second) {
        function.emitError("duplicate prepared code-unit symbol");
        invalid = true;
      }
      if (auto id = function.getCodeUnitId();
          id && !codeUnitIDs.insert(*id).second) {
        function.emitError("duplicate prepared stable code-unit ID");
        invalid = true;
      }
    }
    llvm::DenseSet<uint64_t> declarationIDs;
    for (sim::SimCodeUnitDeclOp declaration :
         design.getBody().front().getOps<sim::SimCodeUnitDeclOp>()) {
      if (!declarationIDs.insert(declaration.getId()).second) {
        declaration.emitError("duplicate stable code-unit declaration ID");
        invalid = true;
      }
      codeUnitIDs.insert(declaration.getId());
    }
    if (invalid)
      return abort();

    OpBuilder helperBuilder = OpBuilder::atBlockEnd(&design.getBody().front());
    for (PreparedUnit &unit : units) {
      sim::SimFuncOp coordinator = unit.function;
      if (!coordinator ||
          !sim::has<sim::metadata::TimingTimerStorage>(coordinator))
        continue;
      Location location = getSemanticLocation(unit.source);
      std::string helperSymbol =
          (coordinator.getSymName() + ".$timing_timer").str();
      std::string helperHierarchy = helperSymbol;
      uint64_t helperCodeUnit = stableCodeUnitID(helperHierarchy);
      if (!functionSymbols.insert(helperSymbol).second ||
          !codeUnitIDs.insert(helperCodeUnit).second) {
        emitError(location)
            << "timer timing-check helper symbol or stable code-unit ID "
               "collides for '"
            << helperHierarchy << "'";
        invalid = true;
        continue;
      }
      sim::SimCodeUnitDeclOp parentDeclaration =
          codeUnitDeclarations.lookup(unit.source);
      if (!parentDeclaration) {
        emitError(location)
            << "timer timing-check coordinator has no code-unit declaration";
        invalid = true;
        continue;
      }
      sim::SimCodeUnitDeclOp::create(
          helperBuilder, location, helperCodeUnit,
          parentDeclaration.getScopeId(), sim::EntryKind::Always,
          helperBuilder.getStringAttr(helperHierarchy),
          helperBuilder.getStringAttr("timing-check timer maturity helper"),
          helperBuilder.getUnitAttr());

      Type contextType = sim::ContextType::get(context);
      Type eventType = sim::EventType::get(context);
      Type signalType = sim::RefType::get(context, helperBuilder.getI1Type());
      SmallVector<Type> inputs{contextType, eventType, signalType};
      SmallVector<DictionaryAttr> argumentAttrs{
          captureMetadata(helperBuilder, sim::CaptureKind::Context),
          captureMetadata(helperBuilder, sim::CaptureKind::Formal),
          captureMetadata(helperBuilder, sim::CaptureKind::Formal)};
      SmallVector<NamedAttribute> attrs{
          helperBuilder.getNamedAttr(
              "code_unit_id", helperBuilder.getI64IntegerAttr(helperCodeUnit)),
          helperBuilder.getNamedAttr("internal", helperBuilder.getUnitAttr()),
          ::talos::schedule::named<::talos::schedule::Field::DetachedRandom>(
              helperBuilder.getUnitAttr()),
          sim::named<sim::metadata::SkewDeadlineHelper>(
              helperBuilder.getUnitAttr()),
          helperBuilder.getNamedAttr(
              "home_region",
              sim::EventRegionAttr::get(context, sim::EventRegion::Reactive)),
          helperBuilder.getNamedAttr("domain", coordinator.getDomainAttr()),
          sim::named<sim::metadata::HierarchicalName>(
              helperBuilder.getStringAttr(helperHierarchy))};
      sim::SimFuncOp helper = sim::SimFuncOp::create(
          helperBuilder, location, helperSymbol,
          FunctionType::get(context, inputs, TypeRange{}),
          sim::EntryKind::Always, attrs, argumentAttrs);
      SymbolTable::setSymbolVisibility(helper,
                                       SymbolTable::Visibility::Private);

      Block &entry = helper.getBody().front();
      Block *wait = new Block();
      Block *publish = new Block();
      helper.getBody().push_back(wait);
      helper.getBody().push_back(publish);
      OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
      cf::BranchOp::create(entryBuilder, location, wait);
      OpBuilder waitBuilder = OpBuilder::atBlockEnd(wait);
      sim::SimSuspendEventOp::create(
          waitBuilder, location, entry.getArgument(1), ValueRange{},
          schedule::ContinuationSiteAttr{},
          sim::EventRegionAttr::get(context, sim::EventRegion::Reactive),
          publish);
      OpBuilder publishBuilder = OpBuilder::atBlockEnd(publish);
      Value oldSignal = sim::SimRefLoadOp::create(publishBuilder, location,
                                                  publishBuilder.getI1Type(),
                                                  entry.getArgument(2));
      Value one = arith::ConstantOp::create(publishBuilder, location,
                                            publishBuilder.getI1Type(),
                                            publishBuilder.getBoolAttr(true));
      Value nextSignal =
          arith::XOrIOp::create(publishBuilder, location, oldSignal, one);
      // IEEE 1800-2023 31.4.2/.3: the delayed event matures in Re-NBA; this
      // once-spawned Reactive helper publishes only a private scalar, leaving
      // the exact coordinator to decide expiry after all producer regions.
      sim::SimRefStoreOp::create(publishBuilder, location, nextSignal,
                                 entry.getArgument(2));
      cf::BranchOp::create(publishBuilder, location, wait);
      sim::mark<sim::metadata::Lowered>(helper);
      sim::set<sim::metadata::TimingTimerHelper>(
          coordinator, FlatSymbolRefAttr::get(context, helper.getSymName()));
    }

    for (auto &terminal : negativeTimingTerminals) {
      if (terminal.delayTicks == 0)
        continue;
      Location location = module.getLoc();
      std::string identity =
          (Twine("negative-timing-delay|") +
           Twine(static_cast<unsigned>(terminal.source.kind)) + "|" +
           Twine(terminal.source.id) + "|" + Twine(terminal.delayTicks))
              .str();
      std::string monitorSymbol = (Twine("__talos_negative_timing_monitor_") +
                                   Twine(terminal.delayedStorage))
                                      .str();
      std::string commitSymbol = monitorSymbol + ".$commit";
      uint64_t monitorID = stableCodeUnitID(identity + "|monitor");
      uint64_t commitID = stableCodeUnitID(identity + "|commit");
      if (!functionSymbols.insert(monitorSymbol).second ||
          !codeUnitIDs.insert(monitorID).second ||
          (terminal.delayTicks > 0 &&
           (!functionSymbols.insert(commitSymbol).second ||
            !codeUnitIDs.insert(commitID).second))) {
        emitError(location)
            << "negative timing-check delayed monitor symbol or stable "
               "code-unit ID collides for '"
            << terminal.sourcePath << "'";
        invalid = true;
        continue;
      }
      terminal.monitorSymbol = monitorSymbol;
      sim::SimCodeUnitDeclOp::create(
          helperBuilder, location, monitorID, terminal.source.scopeId,
          sim::EntryKind::Always, helperBuilder.getStringAttr(monitorSymbol),
          helperBuilder.getStringAttr("negative timing-check delayed monitor"),
          helperBuilder.getUnitAttr());
      if (terminal.delayTicks > 0)
        sim::SimCodeUnitDeclOp::create(
            helperBuilder, location, commitID, terminal.source.scopeId,
            sim::EntryKind::Fork, helperBuilder.getStringAttr(commitSymbol),
            helperBuilder.getStringAttr("negative timing-check delayed commit"),
            helperBuilder.getUnitAttr());

      Type contextType = sim::ContextType::get(context);
      Type valueType = terminal.source.type;
      SmallVector<NamedAttribute> commonAttrs{
          helperBuilder.getNamedAttr("internal", helperBuilder.getUnitAttr()),
          ::talos::schedule::named<::talos::schedule::Field::DetachedRandom>(
              helperBuilder.getUnitAttr()),
          helperBuilder.getNamedAttr(
              "home_region",
              sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
          helperBuilder.getNamedAttr(
              "domain", sim::ExecutionDomainAttr::get(
                            context, sim::ExecutionDomain::Design))};

      sim::SimFuncOp commit;
      if (terminal.delayTicks > 0) {
        SmallVector<NamedAttribute> commitAttrs(commonAttrs);
        commitAttrs.push_back(
            sim::named<sim::metadata::NegativeTimingDelayCommit>(
                helperBuilder.getUnitAttr()));
        commitAttrs.push_back(helperBuilder.getNamedAttr(
            "code_unit_id", helperBuilder.getI64IntegerAttr(commitID)));
        commitAttrs.push_back(sim::named<sim::metadata::HierarchicalName>(
            helperBuilder.getStringAttr(commitSymbol)));
        SmallVector<DictionaryAttr> commitArgAttrs{
            captureMetadata(helperBuilder, sim::CaptureKind::Context),
            captureMetadata(helperBuilder, sim::CaptureKind::Value)};
        commit = sim::SimFuncOp::create(
            helperBuilder, location, commitSymbol,
            FunctionType::get(context, TypeRange{contextType, valueType},
                              TypeRange{}),
            sim::EntryKind::Fork, commitAttrs, commitArgAttrs);
        SymbolTable::setSymbolVisibility(commit,
                                         SymbolTable::Visibility::Private);
        Block &commitEntry = commit.getBody().front();
        Block *publish = new Block();
        publish->addArgument(valueType, location);
        commit.getBody().push_back(publish);
        OpBuilder commitBuilder = OpBuilder::atBlockEnd(&commitEntry);
        Value delay = sim::SimTimeConstantOp::create(
            commitBuilder, location, sim::TimeType::get(context),
            commitBuilder.getI64IntegerAttr(terminal.delayTicks));
        sim::SimSuspendDelayOp::create(
            commitBuilder, location, delay, schedule::TimingSiteAttr{},
            ValueRange{commitEntry.getArgument(1)},
            schedule::ContinuationSiteAttr{},
            sim::EventRegionAttr::get(context, sim::EventRegion::Active),
            publish);
        OpBuilder publishBuilder = OpBuilder::atBlockEnd(publish);
        Value delayed = sim::SimContextStorageOp::create(
            publishBuilder, location, sim::RefType::get(context, valueType),
            commitEntry.getArgument(0),
            publishBuilder.getI64IntegerAttr(terminal.delayedStorage));
        sim::SimRefStoreOp::create(publishBuilder, location,
                                   publish->getArgument(0), delayed);
        sim::SimReturnOp::create(publishBuilder, location, ValueRange{});
        sim::mark<sim::metadata::Lowered>(commit);
      }

      SmallVector<NamedAttribute> monitorAttrs(commonAttrs);
      monitorAttrs.push_back(
          sim::named<sim::metadata::NegativeTimingDelayMonitor>(
              helperBuilder.getUnitAttr()));
      monitorAttrs.push_back(helperBuilder.getNamedAttr(
          "code_unit_id", helperBuilder.getI64IntegerAttr(monitorID)));
      monitorAttrs.push_back(sim::named<sim::metadata::HierarchicalName>(
          helperBuilder.getStringAttr(monitorSymbol)));
      Type sourceHandleType = terminal.source.kind == DescriptorInfo::Kind::Net
                                  ? Type(sim::NetType::get(context, valueType))
                                  : Type(sim::RefType::get(context, valueType));
      SmallVector<DictionaryAttr> monitorArgAttrs{
          captureMetadata(helperBuilder, sim::CaptureKind::Context),
          captureMetadata(helperBuilder,
                          terminal.source.kind == DescriptorInfo::Kind::Net
                              ? sim::CaptureKind::Net
                              : sim::CaptureKind::Storage,
                          terminal.source.id)};
      sim::SimFuncOp monitor = sim::SimFuncOp::create(
          helperBuilder, location, monitorSymbol,
          FunctionType::get(context, TypeRange{contextType, sourceHandleType},
                            TypeRange{}),
          sim::EntryKind::Always, monitorAttrs, monitorArgAttrs);
      SymbolTable::setSymbolVisibility(monitor,
                                       SymbolTable::Visibility::Private);
      Block &monitorEntry = monitor.getBody().front();
      Block *wait = new Block();
      Block *changed = new Block();
      monitor.getBody().push_back(wait);
      monitor.getBody().push_back(changed);
      OpBuilder monitorBuilder = OpBuilder::atBlockEnd(&monitorEntry);
      Value source = monitorEntry.getArgument(1);
      cf::BranchOp::create(monitorBuilder, location, wait);
      OpBuilder waitBuilder = OpBuilder::atBlockEnd(wait);
      sim::SimSuspendChangeOp::create(
          waitBuilder, location, source, ValueRange{},
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, changed);
      OpBuilder changedBuilder = OpBuilder::atBlockEnd(changed);
      Value current = terminal.source.kind == DescriptorInfo::Kind::Net
                          ? Value(sim::SimNetReadOp::create(
                                changedBuilder, location, valueType, source))
                          : Value(sim::SimRefLoadOp::create(
                                changedBuilder, location, valueType, source));
      if (commit) {
        sim::SimSpawnOp transportSpawn = sim::SimSpawnOp::create(
            changedBuilder, location, commit.getSymNameAttr(),
            ValueRange{monitorEntry.getArgument(0), current}, ArrayAttr{},
            ArrayAttr{});
        sim::mark<sim::metadata::NegativeTimingTransportActivation>(
            transportSpawn);
      } else {
        // IEEE 1800-2023 31.9.1: a zero transport delay is part of the same
        // Active-region fixpoint. Publishing directly avoids an artificial
        // zero-delay child and preserves same-slot event cohort ordering.
        Value delayed = sim::SimContextStorageOp::create(
            changedBuilder, location, sim::RefType::get(context, valueType),
            monitorEntry.getArgument(0),
            changedBuilder.getI64IntegerAttr(terminal.delayedStorage));
        sim::SimRefStoreOp::create(changedBuilder, location, current, delayed);
      }
      cf::BranchOp::create(changedBuilder, location, wait);
      sim::mark<sim::metadata::Lowered>(monitor);
    }
  }
  if (invalid)
    return abort();

  rootBuilder = OpBuilder::atBlockEnd(&rootInitializer.getBody().front());
  simContext = rootInitializer.getBody().front().getArgument(0);

  // IEEE 1800-2023 6.17: an event variable declared without an initial value
  // "is initialized to a new synchronization object". A scalar event variable
  // owns an event descriptor, but the events inside an unpacked array or
  // struct live in ordinary storage, whose slots start as the same null
  // handle -- triggering one element would then wake the waiters of every
  // other. Give each slot its own object before any process starts.
  {
    // The number of event slots that `initializeEvents` gives an object.
    std::function<uint64_t(Type)> eventSlots = [&](Type type) -> uint64_t {
      if (isa<sim::EventType>(type))
        return 1;
      if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
        return llvm::SaturatingMultiply<uint64_t>(
            sim::getAggregateNumElements(array),
            eventSlots(array.getElementType()));
      if (!sim::isAggregateType(type))
        return 0;
      uint64_t total = 0;
      for (unsigned index = 0, count = getInitializedMemberCount(type);
           index != count; ++index)
        if (!analysis::hasDeclaredMemberDefault(type, index))
          total = llvm::SaturatingAdd<uint64_t>(
              total, eventSlots(sim::getAggregateElementType(type, index)));
      return total;
    };
    // The declared default of member `index` of `type`, if it has one.
    auto memberDefault = [](Type type, unsigned index) {
      auto record = dyn_cast<sim::UnpackedStructType>(type);
      return record ? dyn_cast_or_null<sim::FrozenConstantAttr>(
                          cast<sim::FieldAttr>(record.getFields()[index])
                              .getInitializer())
                    : sim::FrozenConstantAttr{};
    };
    auto needsManagedDefault = [](Type type) {
      return analysis::holdsStringDefault(type) || holdsContainerDefault(type);
    };
    auto needsStorage = [](sim::FrozenConstantAttr init) {
      return analysis::holdsString(init) ||
             sim::containsSequentialContainer(init.getType());
    };
    // The number of managed members that `initializeManaged` stores.
    std::function<uint64_t(Type)> managedSlots = [&](Type type) -> uint64_t {
      if (!needsManagedDefault(type))
        return 0;
      if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
        return llvm::SaturatingMultiply<uint64_t>(
            sim::getAggregateNumElements(array),
            managedSlots(array.getElementType()));
      uint64_t total = 0;
      for (unsigned index = 0, count = getInitializedMemberCount(type);
           index != count; ++index) {
        sim::FrozenConstantAttr initializer = memberDefault(type, index);
        uint64_t slots =
            !initializer
                ? managedSlots(sim::getAggregateElementType(type, index))
                : uint64_t{needsStorage(initializer)};
        total = llvm::SaturatingAdd<uint64_t>(total, slots);
      }
      return total;
    };
    // Up to this many slots are initialized one store at a time. An array
    // with more is initialized by a loop over its elements, so the generated
    // code grows with the element type rather than the array's size.
    constexpr uint64_t unrolledSlots = 64;
    // Runs `body` on a reference to each element of the unpacked array that
    // `indices` select in `storage`, in a loop, and leaves the root builder
    // after the loop.
    auto forEachElement = [&](Value storage, sim::UnpackedArrayType array,
                              ArrayRef<int64_t> indices,
                              llvm::function_ref<void(Value)> body) {
      Location loc = rootInitializer.getLoc();
      Value whole = storage;
      if (!indices.empty())
        whole = sim::SimRefSubelementOp::create(
            rootBuilder, loc, sim::RefType::get(context, array), storage,
            rootBuilder.getDenseI64ArrayAttr(indices));
      Type i64 = rootBuilder.getI64Type();
      auto constant = [&](int64_t value) -> Value {
        return arith::ConstantOp::create(rootBuilder, loc, i64,
                                         rootBuilder.getI64IntegerAttr(value));
      };
      Region *region = rootBuilder.getInsertionBlock()->getParent();
      Block *header = new Block();
      Block *element = new Block();
      Block *exit = new Block();
      region->push_back(header);
      region->push_back(element);
      region->push_back(exit);
      // The index runs over the declared range, which ref.array_element
      // takes.
      Value index = header->addArgument(i64, loc);
      cf::BranchOp::create(
          rootBuilder, loc, header,
          ValueRange{constant(std::min(array.getLeft(), array.getRight()))});
      rootBuilder.setInsertionPointToEnd(header);
      Value more = arith::CmpIOp::create(
          rootBuilder, loc, arith::CmpIPredicate::sle, index,
          constant(std::max(array.getLeft(), array.getRight())));
      cf::CondBranchOp::create(rootBuilder, loc, more, element, exit);
      rootBuilder.setInsertionPointToEnd(element);
      body(sim::SimRefArrayElementOp::create(
          rootBuilder, loc, sim::RefType::get(context, array.getElementType()),
          whole, index));
      cf::BranchOp::create(rootBuilder, loc, header,
                           ValueRange{arith::AddIOp::create(
                               rootBuilder, loc, index, constant(1))});
      rootBuilder.setInsertionPointToEnd(exit);
    };
    std::function<void(Value, Type, SmallVectorImpl<int64_t> &)>
        initializeEvents = [&](Value storage, Type type,
                               SmallVectorImpl<int64_t> &indices) {
          Location loc = rootInitializer.getLoc();
          if (auto array = dyn_cast<sim::UnpackedArrayType>(type);
              array && eventSlots(array) > unrolledSlots) {
            forEachElement(storage, array, indices, [&](Value element) {
              SmallVector<int64_t> inner;
              initializeEvents(element, array.getElementType(), inner);
            });
            return;
          }
          if (isa<sim::EventType>(type)) {
            Value slot = storage;
            if (!indices.empty())
              slot = sim::SimRefSubelementOp::create(
                  rootBuilder, loc, sim::RefType::get(context, type), storage,
                  rootBuilder.getDenseI64ArrayAttr(indices));
            Value event = sim::SimEventCreateOp::create(
                rootBuilder, loc, sim::EventType::get(context));
            sim::SimRefStoreOp::create(rootBuilder, loc, event, slot);
            return;
          }
          if (!sim::isAggregateType(type))
            return;
          unsigned count = getInitializedMemberCount(type);
          for (unsigned index = 0; index != count; ++index) {
            // A member that declares a default starts as it: a null event.
            if (analysis::hasDeclaredMemberDefault(type, index))
              continue;
            indices.push_back(index);
            initializeEvents(storage, sim::getAggregateElementType(type, index),
                             indices);
            indices.pop_back();
          }
        };
    // IEEE 1800-2023 7.2.2: a managed member's declared default needs a
    // live handle in addition to the storage's initial bits.
    std::function<void(Value, Type, SmallVectorImpl<int64_t> &)>
        initializeManaged = [&](Value storage, Type type,
                                SmallVectorImpl<int64_t> &indices) {
          if (!needsManagedDefault(type))
            return;
          if (auto array = dyn_cast<sim::UnpackedArrayType>(type);
              array && managedSlots(array) > unrolledSlots) {
            forEachElement(storage, array, indices, [&](Value element) {
              SmallVector<int64_t> inner;
              initializeManaged(element, array.getElementType(), inner);
            });
            return;
          }
          Location loc = rootInitializer.getLoc();
          unsigned count = getInitializedMemberCount(type);
          for (unsigned index = 0; index != count; ++index) {
            indices.push_back(index);
            Type member = sim::getAggregateElementType(type, index);
            sim::FrozenConstantAttr initializer = memberDefault(type, index);
            if (!initializer) {
              initializeManaged(storage, member, indices);
            } else if (needsStorage(initializer)) {
              FailureOr<Value> value =
                  sim::materializeFrozenConstant(rootBuilder, loc, initializer);
              if (failed(value)) {
                emitError(loc) << "cannot materialize the declared default of "
                                  "a managed member";
                invalid = true;
              } else {
                Value slot = sim::SimRefSubelementOp::create(
                    rootBuilder, loc, sim::RefType::get(context, member),
                    storage, rootBuilder.getDenseI64ArrayAttr(indices));
                sim::SimRefStoreOp::create(rootBuilder, loc, *value, slot);
              }
            }
            indices.pop_back();
          }
        };
    // Walk the emitted declarations rather than the descriptor map: their IR
    // order is stable, and only design-lifetime storage is elaborated here.
    for (sim::SimStorageDeclOp declaration :
         design.getBody().front().getOps<sim::SimStorageDeclOp>()) {
      Type type = declaration.getType();
      if (declaration.getLifetime() != sim::Lifetime::Design &&
          declaration.getLifetime() != sim::Lifetime::Static)
        continue;
      bool events = typeContainsEvent(type);
      bool managed = needsManagedDefault(type);
      // An explicit scalar initializer supplies either an alias or null. It
      // does not create a fresh synchronization object first (6.17), and the
      // marked initializer function runs below before any process is spawned.
      if (isa<sim::EventType>(type) &&
          sim::has<sim::metadata::EventExplicitInitializer>(declaration))
        events = false;
      if (!events && !managed)
        continue;
      Location location = rootInitializer.getLoc();
      Value storageContext = simContext;
      OpBuilder::InsertionGuard guard(rootBuilder);
      // The loops that initialize a large array need blocks of their own,
      // but every spawn stays in the root initializer's single block. Run
      // them in a helper function that the root initializer calls instead.
      uint64_t slots = llvm::SaturatingAdd<uint64_t>(
          events ? eventSlots(type) : 0, managed ? managedSlots(type) : 0);
      sim::SimFuncOp helper;
      if (slots > unrolledSlots) {
        std::string hierarchy =
            ("__talos_root.$storage_defaults." + Twine(declaration.getId()))
                .str();
        uint64_t id = stableCodeUnitID(hierarchy);
        if (SymbolTable::lookupSymbolIn(design, hierarchy) ||
            llvm::any_of(
                design.getBody().front().getOps<sim::SimCodeUnitDeclOp>(),
                [&](auto unit) { return unit.getId() == id; })) {
          emitError(location)
              << "storage default helper symbol or stable code-unit ID "
                 "collides for '"
              << hierarchy << "'";
          invalid = true;
          continue;
        }
        OpBuilder outline(rootInitializer);
        sim::SimCodeUnitDeclOp::create(
            outline, location, id, declaration.getScopeId(),
            sim::EntryKind::Function, outline.getStringAttr(hierarchy),
            outline.getStringAttr("storage defaults"), outline.getUnitAttr());
        SmallVector<NamedAttribute> attributes{
            outline.getNamedAttr("code_unit_id", outline.getI64IntegerAttr(id)),
            outline.getNamedAttr("internal", outline.getUnitAttr()),
            outline.getNamedAttr(
                "home_region",
                sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
            outline.getNamedAttr("domain",
                                 sim::ExecutionDomainAttr::get(
                                     context, sim::ExecutionDomain::Design)),
            sim::named<sim::metadata::HierarchicalName>(
                outline.getStringAttr(hierarchy)),
            sim::named<sim::metadata::VoidFunction>(outline.getUnitAttr())};
        helper = sim::SimFuncOp::create(
            outline, location, hierarchy,
            FunctionType::get(context, {sim::ContextType::get(context)}, {}),
            sim::EntryKind::Function, attributes,
            {captureMetadata(outline, sim::CaptureKind::Context)});
        SymbolTable::setSymbolVisibility(helper,
                                         SymbolTable::Visibility::Private);
        sim::mark<sim::metadata::Lowered>(helper);
        sim::SimCallOp::create(rootBuilder, location, TypeRange{},
                               FlatSymbolRefAttr::get(helper.getSymNameAttr()),
                               ValueRange{simContext}, ArrayAttr{},
                               ArrayAttr{});
        rootBuilder.setInsertionPointToEnd(&helper.getBody().front());
        storageContext = helper.getArgument(0);
      }
      Value storage = sim::SimContextStorageOp::create(
          rootBuilder, location, sim::RefType::get(context, type),
          storageContext, rootBuilder.getI64IntegerAttr(declaration.getId()));
      SmallVector<int64_t> indices;
      if (events)
        initializeEvents(storage, type, indices);
      if (managed)
        initializeManaged(storage, type, indices);
      if (helper)
        sim::SimReturnOp::create(rootBuilder, location, ValueRange{});
    }
  }

  DenseMap<uint64_t, sim::SimNetDeclOp> mosOutputs;
  for (PreparedUnit &unit : units) {
    if (!unit.mosDelaySource && unit.observerResult != ObserverResult::NetDelay)
      continue;
    Operation *owner =
        unit.mosDelaySource ? unit.source : unit.source->getParentOp();
    auto mos = sim::get<sim::metadata::MosTopologyIds>(owner);
    if (!unit.mosDelaySource && mos &&
        (preparedCaptures.mayRunForeignCode.contains(unit.source) ||
         preparedCaptures.mayPublishSchedulerState.contains(unit.source))) {
      StringRef name =
          preparedCaptures.mayPublishSchedulerState.lookup(unit.source);
      auto error = emitError(getSemanticLocation(unit.source));
      if (!name.empty())
        error << "MOS delay function writes shared variable '" << name << "'";
      else
        error << "MOS delay function may change shared state";
      return abort();
    }
    if (!unit.mosDelaySource && !mos) {
      auto issue = preparedCaptures.netDelayRestrictions.find(unit.source);
      if (issue != preparedCaptures.netDelayRestrictions.end()) {
        auto [source, action] = issue->second;
        auto error = emitError(getSemanticLocation(unit.source));
        if (isa<semantic::SVSubroutineSymbolOp>(source)) {
          StringRef name = getDebugName(source);
          error << "function '"
                << (name.empty() ? getDisplayHierarchyName(source) : name)
                << "' " << action << " in a net delay";
        } else {
          error << "net delay " << action;
        }
        return abort();
      }
    }
    Location location = getSemanticLocation(owner);
    uint64_t scope, netId;
    Type netType;
    std::string hierarchy;
    if (mos) {
      // Name the output in the schedule. Both a drive of the source and
      // a change of the control reach it and can read this delay (28.16).
      if (mosOutputs.empty()) {
        DenseMap<uint64_t, sim::SimNetDeclOp> nets;
        for (auto net : design.getOps<sim::SimNetDeclOp>())
          nets[net.getId()] = net;
        for (auto pass : design.getOps<sim::SimPassSwitchDeclOp>())
          mosOutputs[pass.getId()] = nets.lookup(pass.getLhsNetId());
      }
      auto output =
          mos.empty() ? sim::SimNetDeclOp{} : mosOutputs.lookup(mos[0]);
      if (!output) {
        emitError(location) << "a delayed MOS switch needs an output net";
        return abort();
      }
      netId = output.getId();
      netType = output.getType();
      scope = output.getScopeId();
      if (Operation *source = unit.mosDelaySource) {
        const auto &signal =
            descriptors.find(getBindingReference(source)->path)->second;
        Value input;
        if (signal.kind == DescriptorInfo::Kind::Net)
          input = sim::SimContextNetOp::create(
              rootBuilder, location, sim::NetType::get(context, signal.type),
              simContext, signal.id);
        else
          input = sim::SimContextStorageOp::create(
              rootBuilder, location, sim::RefType::get(context, signal.type),
              simContext, signal.id);
        Value target = sim::SimContextNetOp::create(
            rootBuilder, location, sim::NetType::get(context, netType),
            simContext, netId);
        auto scale = sim::get<sim::metadata::DelayScale>(unit.function);
        auto quantum = sim::get<sim::metadata::DelayQuantum>(unit.function);
        auto unitDelay =
            sim::get<sim::metadata::RuntimePropagationUnitDelay>(unit.function);
        auto sign = source->getAttrOfType<BoolAttr>("is_signed");
        bool isSigned =
            sign ? sign.getValue()
                 : isSignedSemanticType(
                       source->getAttrOfType<TypeAttr>("semantic_type")
                           .getValue());
        for (int64_t id : mos.asArrayRef())
          sim::SimMosAttachDelaySourceOp::create(
              rootBuilder, location, simContext, target, input, id,
              scale.getUInt(), quantum.getUInt(), isSigned,
              unitDelay && unitDelay.getValue());
        continue;
      }
      hierarchy = unit.hierarchy + ".$delay_evaluator";
    } else {
      auto found = descriptors.find(getHierarchyName(owner));
      if (found == descriptors.end() ||
          found->second.kind != DescriptorInfo::Kind::Net) {
        emitError(location) << "runtime delay evaluator has no corresponding net";
        return abort();
      }
      const auto &net = found->second;
      netId = net.id;
      netType = net.type;
      scope = net.scopeId;
      hierarchy = (Twine(getHierarchyName(owner)) + ".$delay_evaluator").str();
    }
    StringAttr symbol =
        builder.getStringAttr((Twine(unit.symbol) + "_binding").str());
    uint64_t id = stableCodeUnitID(hierarchy);
    if (llvm::any_of(
            design.getBody().front().getOps<sim::SimCodeUnitDeclOp>(),
            [&](auto declaration) { return declaration.getId() == id; })) {
      emitError(location) << "net delay evaluator code-unit identity collision";
      return abort();
    }
    OpBuilder evaluatorBuilder(unit.function);
    sim::SimCodeUnitDeclOp::create(
        evaluatorBuilder, location, id, scope, sim::EntryKind::Observer,
        evaluatorBuilder.getStringAttr(hierarchy),
        evaluatorBuilder.getStringAttr("net delay evaluator"),
        evaluatorBuilder.getUnitAttr());
    Type result = unit.function.getFunctionType().getResult(0);
    Type contextType = sim::ContextType::get(context);
    SmallVector<NamedAttribute> attrs{
        evaluatorBuilder.getNamedAttr("code_unit_id",
                                      evaluatorBuilder.getI64IntegerAttr(id)),
        evaluatorBuilder.getNamedAttr("internal",
                                      evaluatorBuilder.getUnitAttr()),
        evaluatorBuilder.getNamedAttr("home_region",
                                      unit.function.getHomeRegionAttr()),
        evaluatorBuilder.getNamedAttr("domain", unit.function.getDomainAttr()),
        sim::named<sim::metadata::HierarchicalName>(
            evaluatorBuilder.getStringAttr(hierarchy)),
        ::talos::schedule::named<::talos::schedule::Field::ObserverWidth>(
            evaluatorBuilder.getI32IntegerAttr(3 * 64)),
        ::talos::schedule::named<::talos::schedule::Field::ObserverFourState>(
            evaluatorBuilder.getBoolAttr(false))};
    auto evaluator = sim::SimFuncOp::create(
        evaluatorBuilder, location, symbol,
        FunctionType::get(context, contextType, result),
        sim::EntryKind::Observer, attrs,
        ArrayRef{captureMetadata(evaluatorBuilder, sim::CaptureKind::Context)});
    SymbolTable::setSymbolVisibility(evaluator,
                                     SymbolTable::Visibility::Private);
    sim::mark<sim::metadata::Lowered>(evaluator);
    Block &entry = evaluator.getBody().front();
    evaluatorBuilder.setInsertionPointToEnd(&entry);
    auto operands =
        materializeRootOperands(unit, evaluatorBuilder, entry.getArgument(0));
    if (failed(operands))
      return abort();
    auto call =
        sim::SimCallOp::create(evaluatorBuilder, location, TypeRange{result},
                               FlatSymbolRefAttr::get(context, unit.symbol),
                               *operands, ArrayAttr{}, ArrayAttr{});
    sim::SimReturnOp::create(evaluatorBuilder, location, call.getResults());
    Value target = sim::SimContextNetOp::create(
        rootBuilder, location, sim::NetType::get(context, netType), simContext,
        rootBuilder.getI64IntegerAttr(netId));
    auto attach = sim::SimNetAttachDelayEvaluatorOp::create(
        rootBuilder, location, simContext, target,
        FlatSymbolRefAttr::get(symbol), rootBuilder.getI64IntegerAttr(id));
    if (mos)
      sim::set<sim::metadata::MosTopologyIds>(attach, mos);
  }
}

} // namespace talos::simlowering
