//===- PrepareRootInitializer.cpp - The root initializer ------------------===//
//
// Fills the root initializer: static initialization, then the spawn order of
// every root process at time zero, the virtual dispatch edges that keep live
// implementations reachable, and the retained coverage symbols. Also the
// operands that bind a code unit's captures where the root initializer or a
// net delay evaluator calls it.
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "DesignDescriptorMaterializer.h"
#include "Detail.h"
#include "PrepareCaptures.h"
#include "PrepareDeclarations.h"
#include "PrepareTopology.h"
#include "PrepareUnits.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/SimulationScheduleAnalysis.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/raw_ostream.h"

#include <functional>
#include <map>
#include <optional>

using namespace mlir;

namespace talos::simlowering {

void DesignPreparation::fillRootInitializer() {
  // Register module paths before variable initializers and root
  // process spawns so source transitions at time zero (including port inputs
  // or aliased initialized inputs) are observed, while variable initializers
  // still write their initial values directly.
  if (!preparedTimingPaths.empty()) {
    llvm::StringMap<PreparedUnit *> unitsBySymbol;
    for (PreparedUnit &unit : units)
      unitsBySymbol.try_emplace(unit.symbol, &unit);
    for (const PreparedTimingPath &rule : preparedTimingPaths) {
      Location loc = getSemanticLocation(rule.declaration);
      Value destination;
      auto id = rootBuilder.getI64IntegerAttr(rule.destination.id);
      if (rule.destination.kind == DescriptorInfo::Kind::Net)
        destination = sim::SimContextNetOp::create(
            rootBuilder, loc, sim::NetType::get(context, rule.destination.type),
            simContext, id);
      else
        destination = sim::SimContextStorageOp::create(
            rootBuilder, loc, sim::RefType::get(context, rule.destination.type),
            simContext, id);
      SmallVector<Value> sources;
      SmallVector<int64_t> sourceRuns;
      for (const NetPathSource &source : rule.sources) {
        auto sourceId = rootBuilder.getI64IntegerAttr(source.descriptor.id);
        if (source.control)
          sources.push_back(sim::SimContextNetOp::create(
              rootBuilder, loc,
              sim::NetType::get(context, source.descriptor.type), simContext,
              sourceId));
        else
          sources.push_back(sim::SimContextDriverOp::create(
              rootBuilder, loc,
              sim::DriverType::get(context, source.descriptor.rootType),
              simContext, sourceId));
        for (uint64_t part :
             {source.control, source.low, source.outputLow, source.width})
          sourceRuns.push_back(static_cast<int64_t>(part));
      }
      Value condition;
      if (rule.conditionKind == 1) {
        PreparedUnit *condUnit =
            rule.conditionEvaluator
                ? unitsBySymbol.lookup(rule.conditionEvaluator.getValue())
                : nullptr;
        if (!condUnit) {
          emitError(loc) << "specify path condition evaluator unit is missing";
          return abort();
        }
        FailureOr<SmallVector<Value>> condOperands =
            materializeRootOperands(*condUnit, rootBuilder, simContext);
        if (failed(condOperands))
          return abort();
        SmallVector<Value> captures(condOperands->begin() + 1,
                                    condOperands->end());
        condition = sim::SimObserverBindOp::create(
            rootBuilder, loc,
            sim::ObserverType::get(context, rootBuilder.getI1Type()),
            rule.conditionEvaluator, captures,
            rootBuilder.getI32IntegerAttr(
                static_cast<int32_t>(captures.size())));
      }
      SmallVector<Value, 2> inputs;
      SmallVector<int64_t, 2> inputLows, inputWidths, inputLsbs;
      for (const auto &input : rule.inputs) {
        Value signal =
            input.descriptor.kind == DescriptorInfo::Kind::Net
                ? Value(sim::SimContextNetOp::create(
                      rootBuilder, loc,
                      sim::NetType::get(context, input.descriptor.type),
                      simContext,
                      rootBuilder.getI64IntegerAttr(input.descriptor.id)))
                : Value(sim::SimContextStorageOp::create(
                      rootBuilder, loc,
                      sim::RefType::get(context, input.descriptor.type),
                      simContext,
                      rootBuilder.getI64IntegerAttr(input.descriptor.id)));
        inputs.push_back(signal);
        inputLows.push_back(static_cast<int64_t>(input.low));
        inputWidths.push_back(static_cast<int64_t>(input.width));
        inputLsbs.push_back(static_cast<int64_t>(input.lsb));
      }
      sim::SimProceduralPathRegisterOp::create(
          rootBuilder, loc, simContext, destination, condition, inputs, sources,
          rootBuilder.getI64IntegerAttr(rule.site),
          rootBuilder.getI64IntegerAttr(rule.outputLow),
          rootBuilder.getI64IntegerAttr(rule.outputWidth),
          rootBuilder.getI64IntegerAttr(rule.outputRootWidth),
          rootBuilder.getDenseI64ArrayAttr(inputLows),
          rootBuilder.getDenseI64ArrayAttr(inputWidths),
          rootBuilder.getDenseI64ArrayAttr(inputLsbs),
          rootBuilder.getBoolAttr(rule.full),
          rootBuilder.getBoolAttr(rule.edgeSensitive),
          rootBuilder.getI32IntegerAttr(rule.edgeIdentifier),
          rootBuilder.getI32IntegerAttr(rule.conditionKind),
          rootBuilder.getI32IntegerAttr(rule.conditionGroup),
          rootBuilder.getDenseI64ArrayAttr(rule.delays),
          rootBuilder.getDenseI64ArrayAttr(rule.pulseReject),
          rootBuilder.getDenseI64ArrayAttr(rule.pulseError),
          rootBuilder.getBoolAttr(rule.pulseOnDetect),
          rootBuilder.getBoolAttr(rule.pulseShowCancelled),
          rootBuilder.getDenseI64ArrayAttr(sourceRuns),
          rootBuilder.getI64IntegerAttr(rule.module));
    }
  }

  // Design variable and static class-property initializers are zero-time
  // private functions. Run all of them before creating any process so initial
  // blocks observe fully initialized static state.
  auto initialize = [&](PreparedUnit &unit) -> LogicalResult {
    // VPI would show the storage as a variable, not as a parameter (37.28).
    if (preserveVPIMethodBindings &&
        sim::has<sim::metadata::StoredParameter>(unit.source))
      return emitError(getSemanticLocation(unit.source))
             << "a parameter of a dynamic array, queue or associative array "
                "type is not supported with VPI access; use --vpi=off";
    auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(unit.source);
    bool initializer = isa<semantic::SVVariableSymbolOp>(unit.source) ||
                       (property && property.getLifetime() ==
                                        semantic::SVVariableLifetime::Static);
    if (!initializer)
      return success();
    FailureOr<SmallVector<Value>> operands =
        materializeRootOperands(unit, rootBuilder, simContext);
    if (failed(operands))
      return failure();
    Value initializationActivation =
        sim::SimRandomInitializationEnterOp::create(
            rootBuilder, unit.function.getLoc(), simContext,
            rootBuilder.getI64IntegerAttr(
                scopes.lookupInitializationRandomScope(unit.source)));
    sim::SimCallOp::create(rootBuilder, unit.function.getLoc(), TypeRange{},
                           FlatSymbolRefAttr::get(context, unit.symbol),
                           *operands, ArrayAttr{}, ArrayAttr{});
    sim::SimRandomInitializationLeaveOp::create(
        rootBuilder, unit.function.getLoc(), simContext,
        initializationActivation);
    return success();
  };
  // A parameter is a constant, so its value is there for every initializer,
  // also for those of the parameters that read it.
  SmallVector<std::pair<int64_t, PreparedUnit *>> parameters;
  SmallVector<PreparedUnit *> others;
  for (PreparedUnit &unit : units)
    if (auto order = sim::get<sim::metadata::StoredParameter>(unit.source))
      parameters.emplace_back(order.getInt(), &unit);
    else
      others.push_back(&unit);
  llvm::sort(parameters, llvm::less_first());
  for (PreparedUnit *unit : llvm::concat<PreparedUnit *>(
           llvm::make_second_range(parameters), others))
    if (failed(initialize(*unit)))
      return abort();

  // Until its first delayed update, a net driver with a delay, or one of a net
  // with a delay, has an unknown output. IEEE 1800-2023 6.7.1 gives a net the
  // value of its drivers but names no value for this time.
  llvm::DenseMap<uint64_t, sim::SimNetDeclOp> nets;
  llvm::DenseMap<uint64_t, sim::SimDriverDeclOp> drivers;
  for (Operation &declaration : design.getBody().front()) {
    if (auto net = dyn_cast<sim::SimNetDeclOp>(declaration))
      nets[net.getId()] = net;
    else if (auto driver = dyn_cast<sim::SimDriverDeclOp>(declaration))
      drivers[driver.getId()] = driver;
  }
  // The bits each driver reaches: those a select out of range misses have no
  // driver and stay z.
  llvm::DenseMap<uint64_t, std::pair<uint64_t, uint64_t>> reachable;
  llvm::DenseSet<uint64_t> runtimeNetDelays;
  for (const auto &entry : continuousDrivers)
    for (const DriverInfo &driver : entry.second) {
      if (driver.reachable)
        reachable[driver.descriptor.id] = *driver.reachable;
      if (driver.descriptor.runtimeNetDelay)
        runtimeNetDelays.insert(driver.descriptor.id);
    }
  std::function<void(Value, uint64_t, uint64_t)> driveUnknown;
  driveUnknown = [&](Value target, uint64_t low, uint64_t width) {
    Location location = target.getLoc();
    Type type = cast<sim::DriverType>(target.getType()).getElementType();
    std::optional<uint64_t> span = sim::getProvenanceSpan(type);
    if (width == 0 || !span)
      return;
    if (low == 0 && width == *span) {
      sim::SimDriverDriveOp::create(
          rootBuilder, location, target,
          createDefaultValue(rootBuilder, location, type));
      return;
    }
    if (sim::getPackedWidth(type)) {
      Type bits = isa<IntegerType>(sim::getPackedScalarType(type))
                      ? Type(IntegerType::get(context, width))
                      : Type(sim::LogicType::get(context, width));
      target = sim::SimDriverExtractOp::create(
          rootBuilder, location, sim::DriverType::get(context, bits), target,
          low);
      driveUnknown(target, 0, width);
      return;
    }
    for (unsigned index = 0, count = sim::getAggregateNumElements(type);
         index != count; ++index) {
      auto element = sim::getAggregateProvenanceSubelement(type, index);
      if (!element)
        return;
      uint64_t begin = std::max(low, element->first);
      uint64_t end =
          std::min(low + width, element->first + uint64_t(element->second));
      if (begin >= end)
        continue;
      Type elementType = sim::getAggregateElementType(type, index);
      Value part = sim::SimDriverSubelementOp::create(
          rootBuilder, location, sim::DriverType::get(context, elementType),
          target,
          rootBuilder.getDenseI64ArrayAttr({static_cast<int64_t>(index)}));
      driveUnknown(part, begin - element->first, end - begin);
    }
  };
  llvm::DenseSet<uint64_t> unknownDrivers;
  auto delayed = [](ArrayRef<int64_t> delays) {
    return llvm::any_of(delays, [](int64_t delay) { return delay > 0; });
  };
  for (PreparedUnit &unit : units) {
    if (!unit.function || (unit.entryKind != sim::EntryKind::Continuous &&
                           unit.entryKind != sim::EntryKind::PortInitialize &&
                           unit.entryKind != sim::EntryKind::PortInput &&
                           unit.entryKind != sim::EntryKind::PortOutput))
      continue;
    // The delay of a sequential user-defined primitive does not apply to its
    // initial value (29.7); the delay of the net it drives does.
    auto primitive = sim::get<sim::metadata::UdpMetadata>(unit.function);
    bool initialized = primitive && primitive.getInitValue();
    auto unitDelays = sim::get<sim::metadata::PropagationDelays>(unit.function);
    bool unitDelayed =
        !initialized &&
        ((unitDelays && delayed(unitDelays.asArrayRef())) ||
         sim::has<sim::metadata::RuntimePropagationUnitDelay>(unit.function));
    for (unsigned index = 1; index < unit.function.getNumArguments(); ++index) {
      if (!isa<sim::DriverType>(unit.function.getArgumentTypes()[index]))
        continue;
      auto descriptor = unit.function.getArgAttrOfType<IntegerAttr>(
          index, sim::metadata::DescriptorId::getNameStr());
      sim::SimDriverDeclOp driver =
          descriptor ? drivers.lookup(descriptor.getValue().getZExtValue())
                     : sim::SimDriverDeclOp{};
      sim::SimNetDeclOp net =
          driver ? nets.lookup(driver.getNetId()) : sim::SimNetDeclOp{};
      if (!net || sim::has<sim::metadata::UserDefinedNet>(net))
        continue;
      auto netDelays = net.getPropagationDelays();
      bool netDelayed = (netDelays && delayed(*netDelays)) ||
                        runtimeNetDelays.contains(driver.getId());
      if ((!unitDelayed && !netDelayed) ||
          !unknownDrivers.insert(driver.getId()).second)
        continue;
      Location location = driver.getLoc();
      Type type = driver.getType();
      Value target = sim::SimContextDriverOp::create(
          rootBuilder, location, sim::DriverType::get(context, type),
          simContext, rootBuilder.getI64IntegerAttr(driver.getId()));
      if (auto bits = reachable.find(driver.getId()); bits != reachable.end())
        driveUnknown(target, bits->second.first, bits->second.second);
    }
  }

  // Initialize every implicit delayed copy after static variable
  // initialization but before any timing coordinator can subscribe.  The
  // once-spawned monitor then transports only real source publications; its
  // initialization cannot manufacture a Clause 31 timing occurrence.
  for (const auto &terminal : negativeTimingTerminals) {
    if (terminal.delayTicks == 0)
      continue;
    Type valueType = terminal.source.type;
    Type sourceHandleType = terminal.source.kind == DescriptorInfo::Kind::Net
                                ? Type(sim::NetType::get(context, valueType))
                                : Type(sim::RefType::get(context, valueType));
    Value source =
        terminal.source.kind == DescriptorInfo::Kind::Net
            ? Value(sim::SimContextNetOp::create(
                  rootBuilder, module.getLoc(), sourceHandleType, simContext,
                  rootBuilder.getI64IntegerAttr(terminal.source.id)))
            : Value(sim::SimContextStorageOp::create(
                  rootBuilder, module.getLoc(), sourceHandleType, simContext,
                  rootBuilder.getI64IntegerAttr(terminal.source.id)));
    Value initial = terminal.source.kind == DescriptorInfo::Kind::Net
                        ? Value(sim::SimNetReadOp::create(
                              rootBuilder, module.getLoc(), valueType, source))
                        : Value(sim::SimRefLoadOp::create(
                              rootBuilder, module.getLoc(), valueType, source));
    Value delayed = sim::SimContextStorageOp::create(
        rootBuilder, module.getLoc(), sim::RefType::get(context, valueType),
        simContext, rootBuilder.getI64IntegerAttr(terminal.delayedStorage));
    sim::SimRefStoreOp::create(rootBuilder, module.getLoc(), initial, delayed);
    sim::SimSpawnOp::create(
        rootBuilder, module.getLoc(),
        FlatSymbolRefAttr::get(context, terminal.monitorSymbol),
        ValueRange{simContext, source}, ArrayAttr{}, ArrayAttr{});
  }

  auto spawnRootUnit = [&](PreparedUnit &unit) -> LogicalResult {
    FailureOr<SmallVector<Value>> operands =
        materializeRootOperands(unit, rootBuilder, simContext);
    if (failed(operands))
      return failure();
    // A process that the compiler made starts outside the initialization stream
    // of its scope (18.14.1).
    Value stream;
    if (!schedule::has<schedule::Field::DetachedRandom>(unit.function))
      stream = sim::SimRandomInitializationEnterOp::create(
          rootBuilder, unit.function.getLoc(), simContext,
          rootBuilder.getI64IntegerAttr(
              scopes.lookupInitializationRandomScope(unit.source)));
    sim::SimSpawnOp::create(rootBuilder, unit.function.getLoc(),
                            sim::ProcessType::get(context),
                            FlatSymbolRefAttr::get(context, unit.symbol),
                            *operands, ArrayAttr{}, ArrayAttr{});
    if (stream)
      sim::SimRandomInitializationLeaveOp::create(
          rootBuilder, unit.function.getLoc(), simContext, stream);
    return success();
  };
  auto isRootSpawned = [](const PreparedUnit &unit) {
    return unit.entryKind != sim::EntryKind::Function &&
           unit.entryKind != sim::EntryKind::Task &&
           unit.entryKind != sim::EntryKind::Observer;
  };
  // The statement an always procedure reaches first, looking through the
  // begin-end blocks that only group what follows.
  std::function<Operation *(Operation *)> leadingStatement =
      [&](Operation *statement) -> Operation * {
    if (!isa<semantic::SVBlockStatementOp, semantic::SVStatementListOp>(
            statement))
      return statement;
    SmallVector<Operation *> children = getChildren(statement);
    if (children.empty())
      return nullptr;
    return leadingStatement(children.front());
  };
  // IEEE 1800-2017 9.2.2.1: "If an always procedure has no control for
  // simulation time to advance, it will create a simulation deadlock
  // condition." Such a procedure does not start by waiting -- it runs its body
  // the moment it is spawned -- so putting it ahead of the continuous drivers
  // would let it read a net before any driver had propagated, where 6.5 makes
  // "the resultant value of multiple drivers ... determined by the resolution
  // function of the net type". A clocking-event or sequence-endpoint monitor
  // carries no procedural block of its own and always begins at its event
  // control.
  auto startsByWaiting = [&](const PreparedUnit &unit) {
    if (unit.entryKind != sim::EntryKind::Always &&
        unit.entryKind != sim::EntryKind::AlwaysFF)
      return false;
    auto procedure = dyn_cast<semantic::SVProceduralBlockSymbolOp>(unit.source);
    if (!procedure)
      return true;
    SmallVector<Operation *> body = getChildren(procedure);
    if (body.empty())
      return false;
    Operation *leading = leadingStatement(body.front());
    return leading && isa<semantic::SVTimedStatementOp>(leading);
  };
  auto hasDeferredTimeZeroActivation = [](const PreparedUnit &unit) {
    return unit.entryKind == sim::EntryKind::AlwaysComb ||
           unit.entryKind == sim::EntryKind::AlwaysLatch;
  };
  // IEEE 1800-2017 4.9.1: a continuous assignment process "is also evaluated at
  // time zero in order to propagate constant values. This includes implicit
  // continuous assignments inferred from port connections." A driver whose
  // source is constant never transitions afterwards, so this time-zero
  // evaluation is the only one it gets; ordering it after an initial process
  // that reads the driven net leaves that read observing the net's default
  // value forever.
  auto propagatesConstantsAtTimeZero = [](const PreparedUnit &unit) {
    return analysis::isConnection(unit.entryKind) ||
           unit.entryKind == sim::EntryKind::PortInitialize;
  };
  auto initializesEventInput = [](const PreparedUnit &unit) {
    if (unit.entryKind != sim::EntryKind::PortInput &&
        unit.entryKind != sim::EntryKind::PortInitialize)
      return false;
    auto connection = dyn_cast<semantic::SVPortConnectionOp>(unit.source);
    return connection &&
           connection.getDirection() == semantic::SVArgumentDirection::In &&
           isa<semantic::EventType>(connection.getFormalType());
  };
  struct WatchedPaths {
    SmallVector<std::string> all;
    SmallVector<std::string> signalTriggers;
    SmallVector<std::string> eventOperands;
    bool hasEvent = false;
    bool hasSignal = false;
    bool unresolvedEventCall = false;
  };
  // The variables and nets of every interface instance, by what an access
  // through a virtual interface names: it may hold any instance of its
  // interface (IEEE 1800-2023 25.9).
  std::optional<llvm::StringMap<SmallVector<StringRef>>> interfaceStorage;
  auto getInterfaceStorage =
      [&](semantic::SVMemberAccessExpressionOp access) -> ArrayRef<StringRef> {
    auto member = access->getAttrOfType<StringAttr>("member_name");
    std::optional<std::string> key =
        member ? getVirtualInterfaceKey(access, member.getValue())
               : std::nullopt;
    if (!key)
      return {};
    if (!interfaceStorage) {
      interfaceStorage.emplace();
      semanticRoot->walk([&](Operation *symbol) {
        semantic::SVInstanceBodySymbolOp body;
        if (isa<semantic::SVVariableSymbolOp, semantic::SVNetSymbolOp>(symbol))
          body = getInterfaceMemberOwner(symbol);
        if (!body)
          return;
        std::string name;
        llvm::raw_string_ostream(name)
            << body->getAttr("virtual_interface_identity") << "\n"
            << getInstanceMemberPath(symbol);
        (*interfaceStorage)[name].push_back(getHierarchyName(symbol));
      });
    }
    auto found = interfaceStorage->find(*key);
    return found == interfaceStorage->end() ? ArrayRef<StringRef>{}
                                            : found->second;
  };
  auto leadingWatchedPaths = [&](const PreparedUnit &unit) {
    WatchedPaths result;
    auto procedure = dyn_cast<semantic::SVProceduralBlockSymbolOp>(unit.source);
    auto collectExpression = [&](Operation *expression, bool signalTrigger) {
      auto watch = [&](StringRef path) {
        result.all.push_back(path.str());
        (signalTrigger ? result.signalTriggers : result.eventOperands)
            .push_back(path.str());
      };
      expression->walk([&](Operation *nested) {
        if (auto referenced =
                nested->getAttrOfType<StringAttr>("referenced_path"))
          watch(referenced.getValue());
        if (auto access =
                dyn_cast<semantic::SVMemberAccessExpressionOp>(nested))
          for (StringRef path : getInterfaceStorage(access))
            watch(path);
        auto call = dyn_cast<semantic::SVCallExpressionOp>(nested);
        if (!call)
          return;
        Operation *target = resolveDirectCallee(call);
        SmallVector<const PreparedVirtualInterfaceCallee *> virtualTargets =
            preparedUnits.resolveVirtualInterfaceCallees(call);
        FailureOr<Type> callType = queryNormalizedSemanticType(call);
        if (!target && virtualTargets.empty()) {
          result.unresolvedEventCall |=
              succeeded(callType) && isa<sim::EventType>(*callType);
          return;
        }
        auto collectReads = [&](Operation *callee) {
          for (const auto &read : unitReadCaptures[callee]) {
            result.all.push_back(read.getKey().str());
            if (signalTrigger)
              result.signalTriggers.push_back(read.getKey().str());
          }
        };
        collectReads(target);
        for (const PreparedVirtualInterfaceCallee *candidate : virtualTargets)
          collectReads(candidate->source);
      });
    };
    auto collectEvent = [&](semantic::SVSignalEventControlOp event) {
      SmallVector<Operation *> children = getChildren(event);
      if (children.empty())
        return;
      FailureOr<Type> type = queryNormalizedSemanticType(children.front());
      if (failed(type)) {
        result.unresolvedEventCall = true;
        return;
      }
      bool signal = !isa<sim::EventType>(*type);
      result.hasSignal |= signal;
      result.hasEvent |= !signal;
      collectExpression(children.front(), signal);
    };
    if (!procedure) {
      // Clocking-event and sequence-endpoint monitors have no procedural
      // wrapper. Classify each watched primary exactly as an ordinary event
      // list does; an iff guard is a condition, not a trigger that must arm
      // ahead of its time-zero producer.
      unit.source->walk(
          [&](semantic::SVSignalEventControlOp event) { collectEvent(event); });
      return result;
    }
    SmallVector<Operation *> body = getChildren(procedure);
    Operation *leading = body.empty() ? nullptr : leadingStatement(body[0]);
    auto timed = dyn_cast_or_null<semantic::SVTimedStatementOp>(leading);
    SmallVector<Operation *> timedChildren =
        timed ? getChildren(timed) : SmallVector<Operation *>{};
    if (timedChildren.empty())
      return result;
    Operation *control = timedChildren.front();
    if (auto event = dyn_cast<semantic::SVSignalEventControlOp>(control))
      collectEvent(event);
    else if (auto list = dyn_cast<semantic::SVEventListControlOp>(control))
      for (Operation *member : getChildren(list))
        if (auto event = dyn_cast<semantic::SVSignalEventControlOp>(member))
          collectEvent(event);
    return result;
  };

  // The path that has the storage of `path`, which may be a part of it.
  auto storagePath = [&](StringRef path) -> StringRef {
    llvm::StringSet<> visited;
    while (visited.insert(path).second) {
      auto alias = portAliases.aliases.find(path);
      if (alias != portAliases.aliases.end()) {
        path = alias->second;
        continue;
      }
      auto member = portAliases.interfaceAliases.find(path);
      if (member == portAliases.interfaceAliases.end())
        break;
      path = member->second;
    }
    return path;
  };
  // An event control keeps the event it first sees (15.5.5.1). Start
  // event-only waits after all connections, even when only the index
  // comes from a connection (4.7, 4.9.1).
  bool hasHandles = analysis::hasHandleStorage(design);
  llvm::StringSet<> waitedEventStorage;
  llvm::SmallPtrSet<PreparedUnit *, 4> eventWaits;
  for (PreparedUnit &unit : units) {
    if (!isRootSpawned(unit) || !startsByWaiting(unit))
      continue;
    WatchedPaths watched = leadingWatchedPaths(unit);
    for (StringRef path : watched.eventOperands)
      waitedEventStorage.insert(storagePath(path));
    if (hasHandles && watched.hasEvent && !watched.hasSignal)
      eventWaits.insert(&unit);
  }
  // The variable that a port connection assigns.
  auto connectionDestination =
      [&](semantic::SVPortConnectionOp connection) -> std::string {
    if (connection.getDirection() == semantic::SVArgumentDirection::Out)
      if (Operation *actual = getPortActualLValue(connection))
        if (FailureOr<StaticStorageView> view = getStaticStorageView(actual);
            succeeded(view))
          return storagePath(view->path).str();
    return connection.getInternalPath().value_or(StringRef{}).str();
  };
  auto initializesWaitedAggregate = [&](const PreparedUnit &unit) {
    if (unit.entryKind != sim::EntryKind::PortInput &&
        unit.entryKind != sim::EntryKind::PortInitialize &&
        unit.entryKind != sim::EntryKind::PortOutput)
      return false;
    auto connection = dyn_cast<semantic::SVPortConnectionOp>(unit.source);
    return connection &&
           !isa<semantic::EventType>(connection.getFormalType()) &&
           containsEventHandle(connection.getFormalType()) &&
           waitedEventStorage.contains(connectionDestination(connection));
  };
  auto isComputedEventInput = [&](const PreparedUnit &unit) {
    if (initializesWaitedAggregate(unit))
      return true;
    if (!initializesEventInput(unit))
      return false;
    auto connection = cast<semantic::SVPortConnectionOp>(unit.source);
    Operation *actual = getSingleRegionRoot(connection.getActual());
    return !isa_and_nonnull<semantic::SVNamedValueExpressionOp,
                            semantic::SVHierarchicalValueExpressionOp>(actual);
  };

  // Establish explicit always-process sensitivities before initial processes
  // can trigger events or mutate their watched values. This deterministic
  // Active-region order prevents a source-order race from losing an event
  // before an `always @(event)` has suspended. An always process that is left
  // out of that first group carries the reason on its function, so the compute
  // graph does not order it ahead of the initial procedures it now follows.
  SmallVector<PreparedUnit *> earlyEventInputs;
  SmallVector<PreparedUnit *> computedEventInputs;
  for (PreparedUnit &unit : units) {
    if (isRootSpawned(unit) && initializesWaitedAggregate(unit)) {
      bool hasCall = false;
      cast<semantic::SVPortConnectionOp>(unit.source)
          .getActual()
          .walk([&](semantic::SVCallExpressionOp) { hasCall = true; });
      if (hasCall) {
        emitError(getSemanticLocation(unit.source))
            << "computed event input startup dependency has unresolved call "
               "effects";
        return abort();
      }
      earlyEventInputs.push_back(&unit);
      computedEventInputs.push_back(&unit);
    } else if (isRootSpawned(unit) && initializesEventInput(unit)) {
      earlyEventInputs.push_back(&unit);
      if (isComputedEventInput(unit))
        computedEventInputs.push_back(&unit);
    }
    if (isRootSpawned(unit) && sim::isStartupEntryKind(unit.entryKind) &&
        !startsByWaiting(unit) && !propagatesConstantsAtTimeZero(unit))
      ::talos::schedule::set<sim::startupWithoutSuspensionAttrName>(
          unit.function, UnitAttr::get(context));
  }
  if (!earlyEventInputs.empty()) {
    llvm::StringMap<unsigned> producerByPath;
    for (auto [index, unit] : llvm::enumerate(earlyEventInputs)) {
      auto connection = cast<semantic::SVPortConnectionOp>(unit->source);
      StringRef internal = connection.getInternalPath().value_or(StringRef{});
      if (internal.empty() ||
          !producerByPath.try_emplace(internal, index).second) {
        emitError(getSemanticLocation(connection))
            << "cell-backed event input port has no unique destination";
        return abort();
      }
    }
    SmallVector<SmallVector<unsigned>> dependents(earlyEventInputs.size());
    SmallVector<unsigned> dependencyCounts(earlyEventInputs.size());
    for (auto [consumer, unit] : llvm::enumerate(earlyEventInputs)) {
      auto connection = cast<semantic::SVPortConnectionOp>(unit->source);
      Operation *actual = getSingleRegionRoot(connection.getActual());
      StringRef path;
      if (auto named =
              dyn_cast_or_null<semantic::SVNamedValueExpressionOp>(actual))
        path = named.getReferencedPath();
      else if (auto hierarchical =
                   dyn_cast_or_null<semantic::SVHierarchicalValueExpressionOp>(
                       actual))
        path = hierarchical.getReferencedPath();
      else if (auto member =
                   dyn_cast_or_null<semantic::SVMemberAccessExpressionOp>(
                       actual))
        path = member.getReferencedPath();
      llvm::StringSet<> visited;
      while (!path.empty() && visited.insert(path).second) {
        auto producer = producerByPath.find(path);
        if (producer != producerByPath.end()) {
          dependents[producer->second].push_back(consumer);
          ++dependencyCounts[consumer];
          break;
        }
        auto alias = portAliases.aliases.find(path);
        if (alias == portAliases.aliases.end())
          break;
        path = alias->second;
      }
    }
    SmallVector<unsigned> ready;
    for (auto [index, count] : llvm::enumerate(dependencyCounts))
      if (count == 0)
        ready.push_back(index);
    SmallVector<PreparedUnit *> ordered;
    for (size_t cursor = 0; cursor != ready.size(); ++cursor) {
      unsigned producer = ready[cursor];
      ordered.push_back(earlyEventInputs[producer]);
      for (unsigned consumer : dependents[producer])
        if (--dependencyCounts[consumer] == 0)
          ready.push_back(consumer);
    }
    if (ordered.size() != earlyEventInputs.size()) {
      emitError(getSemanticLocation(earlyEventInputs.front()->source))
          << "cell-backed event input port dependency is cyclic";
      return abort();
    }
    earlyEventInputs = std::move(ordered);
  }
  llvm::SmallPtrSet<PreparedUnit *, 32> startupSet;
  llvm::SmallPtrSet<PreparedUnit *, 4> mixedWaits;
  SmallVector<PreparedUnit *> startupOrder;
  if (!computedEventInputs.empty()) {
    ::talos::schedule::set<sim::computedEventStartupAttrName>(
        design, UnitAttr::get(context));
    llvm::DenseMap<PreparedUnit *, unsigned> unitOrder;
    for (auto [index, unit] : llvm::enumerate(units))
      unitOrder[&unit] = index;

    // Whole ref/input aliases are the same event cell regardless of spelling.
    // Canonicalize them bidirectionally so producer and consumer paths meet.
    llvm::StringMap<SmallVector<std::string, 2>> aliasNeighbors;
    for (const auto &[path, target] : portAliases.aliases) {
      auto view = portAliases.refViews.find(path);
      if (view != portAliases.refViews.end() &&
          (!view->second.identity || view->second.offset != 0 ||
           view->second.packedOffset != 0 || !view->second.indices.empty()))
        continue;
      aliasNeighbors[path].push_back(target);
      aliasNeighbors[target].push_back(path.str());
    }
    llvm::StringMap<std::string> canonicalPaths;
    auto canonicalPath = [&](StringRef input) -> std::string {
      if (auto found = canonicalPaths.find(input);
          found != canonicalPaths.end())
        return found->second;
      llvm::StringSet<> visited;
      SmallVector<std::string> pending{input.str()};
      std::string canonical = input.str();
      for (size_t cursor = 0; cursor != pending.size(); ++cursor) {
        StringRef path = pending[cursor];
        if (!visited.insert(path).second)
          continue;
        if (path.compare(canonical) < 0)
          canonical = path.str();
        if (auto found = aliasNeighbors.find(path);
            found != aliasNeighbors.end())
          llvm::append_range(pending, found->second);
      }
      for (StringRef path : visited.keys())
        canonicalPaths[path] = canonical;
      return canonical;
    };

    llvm::StringMap<SmallVector<PreparedUnit *, 1>> producersByPath;
    auto addProducer = [&](StringRef path, PreparedUnit *producer) {
      if (path.empty())
        return;
      auto &producers = producersByPath[canonicalPath(path)];
      if (!llvm::is_contained(producers, producer))
        producers.push_back(producer);
    };
    for (PreparedUnit &unit : units) {
      if (!isRootSpawned(unit) || !propagatesConstantsAtTimeZero(unit))
        continue;
      if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(unit.source);
          connection &&
          connection.getDirection() == semantic::SVArgumentDirection::In)
        addProducer(connection.getInternalPath().value_or(StringRef{}), &unit);
      for (const auto &path : unitWrittenCaptures[unit.source])
        addProducer(path.getKey(), &unit);
    }

    llvm::SmallPtrSet<PreparedUnit *, 16> allEventInputs(
        earlyEventInputs.begin(), earlyEventInputs.end());
    llvm::SmallPtrSet<PreparedUnit *, 16> computedEventSet(
        computedEventInputs.begin(), computedEventInputs.end());
    llvm::SmallPtrSet<PreparedUnit *, 16> featureEventInputs(
        computedEventInputs.begin(), computedEventInputs.end());
    llvm::StringMap<PreparedUnit *> eventProducerByPath;
    for (PreparedUnit *unit : earlyEventInputs) {
      auto connection = cast<semantic::SVPortConnectionOp>(unit->source);
      StringRef internal = connection.getInternalPath().value_or(StringRef{});
      if (!internal.empty())
        eventProducerByPath[canonicalPath(internal)] = unit;
    }
    llvm::DenseMap<PreparedUnit *, SmallVector<PreparedUnit *>>
        featureDependents;
    for (PreparedUnit *consumer : earlyEventInputs) {
      if (isComputedEventInput(*consumer))
        continue;
      auto connection = cast<semantic::SVPortConnectionOp>(consumer->source);
      Operation *actual = getSingleRegionRoot(connection.getActual());
      auto path = actual ? actual->getAttrOfType<StringAttr>("referenced_path")
                         : StringAttr{};
      if (!path)
        continue;
      auto producer = eventProducerByPath.find(canonicalPath(path.getValue()));
      if (producer != eventProducerByPath.end())
        featureDependents[producer->second].push_back(consumer);
    }
    SmallVector<PreparedUnit *> featureWorklist(featureEventInputs.begin(),
                                                featureEventInputs.end());
    while (!featureWorklist.empty()) {
      PreparedUnit *producer = featureWorklist.pop_back_val();
      for (PreparedUnit *consumer : featureDependents.lookup(producer))
        if (featureEventInputs.insert(consumer).second)
          featureWorklist.push_back(consumer);
    }

    startupSet.insert(featureEventInputs.begin(), featureEventInputs.end());
    SmallVector<PreparedUnit *> pending(featureEventInputs.begin(),
                                        featureEventInputs.end());
    llvm::DenseMap<PreparedUnit *, SmallVector<PreparedUnit *, 2>> dependents;
    llvm::DenseMap<PreparedUnit *, unsigned> dependencyCounts;
    llvm::DenseSet<std::pair<PreparedUnit *, PreparedUnit *>> edges;
    auto addDependency = [&](PreparedUnit *producer, PreparedUnit *consumer) {
      if (!edges.insert({producer, consumer}).second)
        return;
      dependents[producer].push_back(consumer);
      ++dependencyCounts[consumer];
    };
    for (size_t cursor = 0; cursor != pending.size(); ++cursor) {
      PreparedUnit *consumer = pending[cursor];
      if (computedEventSet.contains(consumer)) {
        std::string destination = canonicalPath(connectionDestination(
            cast<semantic::SVPortConnectionOp>(consumer->source)));
        for (const auto &written : unitWrittenCaptures[consumer->source])
          if (canonicalPath(written.getKey()) != destination &&
              canonicalPath(storagePath(written.getKey())) != destination) {
            emitError(getSemanticLocation(consumer->source))
                << "computed event input startup expression has effects "
                   "outside its formal";
            return abort();
          }
      }
      auto addReadDependencies = [&](StringRef path) -> LogicalResult {
        auto found = producersByPath.find(canonicalPath(path));
        if (found == producersByPath.end())
          found = producersByPath.find(canonicalPath(storagePath(path)));
        if (found == producersByPath.end())
          return success();
        for (PreparedUnit *producer : found->second) {
          if (producer == consumer) {
            emitError(getSemanticLocation(consumer->source))
                << "computed event input startup dependency is cyclic";
            return failure();
          }
          if (allEventInputs.contains(producer) &&
              !featureEventInputs.contains(producer))
            continue;
          addDependency(producer, consumer);
          if (startupSet.insert(producer).second)
            pending.push_back(producer);
        }
        return success();
      };
      // An output port that is copied early reads nothing but its source: the
      // destination is a fixed part of a variable.
      auto copied = dyn_cast<semantic::SVPortConnectionOp>(consumer->source);
      bool copiesOutput =
          copied && computedEventSet.contains(consumer) &&
          copied.getDirection() == semantic::SVArgumentDirection::Out;
      if (!copiesOutput)
        for (const auto &read : unitReadCaptures[consumer->source])
          if (failed(addReadDependencies(read.getKey())))
            return abort();
      // An output port's internal source is implicit in its semantic
      // connection rather than represented by an expression region, so the
      // capture inventory only contains the external destination. Follow the
      // internal source explicitly when it lies in a computed-event startup
      // closure.
      if (auto connection =
              dyn_cast<semantic::SVPortConnectionOp>(consumer->source);
          connection &&
          connection.getDirection() == semantic::SVArgumentDirection::Out)
        if (failed(addReadDependencies(
                connection.getInternalPath().value_or(StringRef{}))))
          return abort();
    }

    for (auto &entry : dependents)
      llvm::sort(entry.second, [&](PreparedUnit *lhs, PreparedUnit *rhs) {
        return unitOrder.lookup(lhs) < unitOrder.lookup(rhs);
      });
    std::map<unsigned, PreparedUnit *> ready;
    for (PreparedUnit &unit : units)
      if (startupSet.contains(&unit) && dependencyCounts.lookup(&unit) == 0)
        ready.emplace(unitOrder.lookup(&unit), &unit);
    while (!ready.empty()) {
      auto next = ready.begin();
      PreparedUnit *producer = next->second;
      ready.erase(next);
      startupOrder.push_back(producer);
      for (PreparedUnit *consumer : dependents[producer])
        if (--dependencyCounts[consumer] == 0)
          ready.emplace(unitOrder.lookup(consumer), consumer);
    }
    if (startupOrder.size() != startupSet.size()) {
      emitError(getSemanticLocation(computedEventInputs.front()->source))
          << "computed event input startup dependency is cyclic";
      return abort();
    }

    llvm::StringSet<> featureOutputs;
    for (PreparedUnit *unit : featureEventInputs) {
      auto connection = cast<semantic::SVPortConnectionOp>(unit->source);
      featureOutputs.insert(canonicalPath(connectionDestination(connection)));
    }
    for (PreparedUnit &unit : units) {
      if (!isRootSpawned(unit) || !startsByWaiting(unit))
        continue;
      WatchedPaths watched = leadingWatchedPaths(unit);
      bool affected = llvm::any_of(watched.all, [&](const std::string &path) {
        return featureOutputs.contains(canonicalPath(path)) ||
               featureOutputs.contains(canonicalPath(storagePath(path)));
      });
      if (!affected)
        continue;
      if (watched.unresolvedEventCall) {
        emitError(getSemanticLocation(unit.source))
            << "computed event input startup ordering cannot resolve this "
               "event-control call";
        return abort();
      }
      bool observesPrerequisite =
          llvm::any_of(watched.signalTriggers, [&](const std::string &path) {
            auto found = producersByPath.find(canonicalPath(path));
            return found != producersByPath.end() &&
                   llvm::any_of(found->second, [&](PreparedUnit *producer) {
                     return startupSet.contains(producer) &&
                            !featureEventInputs.contains(producer);
                   });
          });
      if (observesPrerequisite) {
        emitError(getSemanticLocation(unit.source))
            << "computed event input startup dependency is cyclic through "
               "this event control";
        return abort();
      }
      // A mixed list needs the event input but must still see the first
      // change of a signal driven by another connection (9.4.2.1).
      if (!eventWaits.contains(&unit)) {
        mixedWaits.insert(&unit);
        ::talos::schedule::set<sim::computedEventStartupAttrName>(
            unit.function, UnitAttr::get(context));
      }
    }
  }

  for (PreparedUnit *unit : earlyEventInputs)
    if (!startupSet.contains(unit) && failed(spawnRootUnit(*unit)))
      return abort();
  for (PreparedUnit &unit : units)
    if (isRootSpawned(unit) && startsByWaiting(unit) &&
        !eventWaits.contains(&unit) && !mixedWaits.contains(&unit) &&
        failed(spawnRootUnit(unit)))
      return abort();
  for (PreparedUnit *unit : startupOrder) {
    ::talos::schedule::set<sim::computedEventStartupAttrName>(
        unit->function, UnitAttr::get(context));
    if (failed(spawnRootUnit(*unit)))
      return abort();
  }

  for (PreparedUnit &unit : units)
    if (mixedWaits.contains(&unit) && failed(spawnRootUnit(unit)))
      return abort();

  // Then propagate the continuous drivers, so a constant reaches its readers
  // instead of racing them in source order. Re-evaluation stays event-driven,
  // so this only fixes which side of the time-zero race a constant lands on.
  for (PreparedUnit &unit : units)
    if (isRootSpawned(unit) && !initializesEventInput(unit) &&
        !startupSet.contains(&unit) && !startsByWaiting(unit) &&
        propagatesConstantsAtTimeZero(unit))
      if (failed(spawnRootUnit(unit)))
        return abort();
  for (PreparedUnit &unit : units)
    if (eventWaits.contains(&unit) && failed(spawnRootUnit(unit)))
      return abort();

  // IEEE 1800-2017 9.2.2.2 requires the automatic time-zero activation of an
  // always_comb procedure to occur after all initial and always procedures
  // have started. Section 9.2.2.3 applies the same rule to always_latch.
  for (PreparedUnit &unit : units) {
    if (!isRootSpawned(unit) || startsByWaiting(unit) ||
        propagatesConstantsAtTimeZero(unit) ||
        hasDeferredTimeZeroActivation(unit))
      continue;
    if (failed(spawnRootUnit(unit)))
      return abort();
  }
  for (PreparedUnit &unit : units)
    if (isRootSpawned(unit) && hasDeferredTimeZeroActivation(unit))
      if (failed(spawnRootUnit(unit)))
        return abort();
  // Make virtual dispatch edges visible to generic symbol reachability while
  // the prepared semantic calls still retain their static method identity.
  // A live virtual call keeps every effective implementation compatible with
  // its receiver type; a dead caller contributes no roots. The early
  // devirtualization pass compacts the surviving slots after symbol DCE.
  {
    analysis::ClassDispatchAnalysis dispatch(design);
    llvm::StringMap<sim::SimClassMethodDeclOp> methods;
    sim::forEachDesignOp(design, [&](sim::SimClassMethodDeclOp method) {
      methods[method.getSymName()] = method;
    });
    llvm::StringMap<SmallVector<Attribute>> targetsByMethod;
    llvm::DenseMap<Operation *, llvm::SetVector<Attribute>> targetsByFunction;
    llvm::DenseSet<std::pair<Operation *, Operation *>>
        retainedDispatchFamilies;
    // Covergroup templates remain in the semantic root until LowerUnit
    // materializes sample helpers. Their virtual/interface calls are outside
    // the design body but require the same compatible implementation roots.
    module.walk([&](semantic::SVCallExpressionOp call) {
      if (!sim::has<sim::metadata::ClassVirtual>(call))
        return;
      auto reference = sim::get<sim::metadata::ClassMethod>(call);
      auto slot = sim::get<sim::metadata::ClassSlot>(call);
      auto signature = sim::get<sim::metadata::ClassSignature>(call);
      auto found =
          reference ? methods.find(reference.getValue()) : methods.end();
      if (found == methods.end() || !slot || !signature)
        return;
      sim::SimClassMethodDeclOp method = found->second;
      auto [cached, inserted] =
          targetsByMethod.try_emplace(method.getSymName());
      if (inserted) {
        sim::SimClassDeclOp owner = dispatch.lookup(method.getOwner());
        for (sim::SimClassMethodDeclOp target :
             dispatch.compatibleImplementations(
                 owner, slot.getValue().getZExtValue(),
                 signature.getValue().getZExtValue(), method.getIsTask()))
          cached->second.push_back(
              FlatSymbolRefAttr::get(context, target.getSymName()));
      }
      if (sim::SimFuncOp function = call->getParentOfType<sim::SimFuncOp>();
          function &&
          retainedDispatchFamilies.insert({function, method}).second)
        targetsByFunction[function].insert(cached->second.begin(),
                                           cached->second.end());
      if (call->getParentOfType<semantic::SVCovergroupTypeOp>() &&
          retainedDispatchFamilies.insert({nullptr, method}).second)
        retainedCoverageSymbols.insert(cached->second.begin(),
                                       cached->second.end());
    });
    for (auto &[operation, targetSet] : targetsByFunction) {
      sim::SimFuncOp function = cast<sim::SimFuncOp>(operation);
      OpBuilder markerBuilder =
          OpBuilder::atBlockBegin(&function.getBody().front());
      sim::SimClassDispatchTargetsOp::create(
          markerBuilder, function.getLoc(),
          builder.getArrayAttr(targetSet.getArrayRef()));
    }
  }

  if (!retainedCoverageSymbols.empty())
    cov::set<cov::RetainedSymbols>(
        rootInitializer,
        builder.getArrayAttr(retainedCoverageSymbols.getArrayRef()));
  sim::SimReturnOp::create(rootBuilder, module.getLoc(), ValueRange{});
}

FailureOr<SmallVector<Value>> DesignPreparation::materializeRootOperands(
    PreparedUnit &unit, OpBuilder &bindingBuilder, Value bindingContext) {
  SmallVector<Value> operands{bindingContext};
  for (unsigned index = 1; index < unit.function.getNumArguments(); ++index) {
    DictionaryAttr attrs = unit.function.getArgAttrDict(index);
    auto kind = dyn_cast_or_null<sim::CaptureKindAttr>(
        attrs ? attrs.get(sim::metadata::CaptureKind::getNameStr())
              : Attribute{});
    auto descriptor = attrs ? attrs.getAs<IntegerAttr>(
                                  sim::metadata::DescriptorId::getNameStr())
                            : IntegerAttr{};
    if (!kind || !descriptor) {
      unit.function.emitError() << "root-invoked argument #" << index
                                << " has no descriptor capture metadata";
      return failure();
    }
    uint64_t id = descriptor.getValue().getZExtValue();
    Type type = unit.function.getArgumentTypes()[index];
    Location loc = unit.function.getLoc();
    switch (kind.getValue()) {
    case sim::CaptureKind::Storage:
    case sim::CaptureKind::Net:
    case sim::CaptureKind::Driver: {
      FailureOr<Value> signal =
          bindSignalCapture(bindingBuilder, loc, type, attrs, bindingContext);
      if (failed(signal))
        return failure();
      operands.push_back(*signal);
      break;
    }
    case sim::CaptureKind::Event:
      operands.push_back(sim::SimContextEventOp::create(
                             bindingBuilder, loc, type, bindingContext,
                             bindingBuilder.getI64IntegerAttr(id))
                             .getResult());
      break;
    case sim::CaptureKind::Context:
    case sim::CaptureKind::Formal:
    case sim::CaptureKind::Value:
      unit.function.emitError()
          << "root-invoked argument #" << index
          << " cannot be materialized by the root initializer";
      return failure();
    }
  }
  return operands;
}

} // namespace talos::simlowering
