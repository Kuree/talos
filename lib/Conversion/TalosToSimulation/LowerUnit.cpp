//===- LowerUnit.cpp - Lower one frozen code unit to SSA and CF ===//
//
// Lowers the semantic tree in one isolated `simulation.func` to an SSA CFG.
// Shared symbol, type, and callable facts come from the prepared
// UnitLoweringInputs analysis. Workers mutate their own units and use cached
// metadata rather than reading mutable sibling function attributes.
//
//===----------------------------------------------------------------------===//

#include "LowerUnit.h"
#include "RandomArithmetic.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Runtime/OutputItemFlags.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHash.h"
#include "talos/Runtime/TimingPathDelays.h"

#include "talos/Conversion/TalosToSimulation.h"
#include "talos/Dialect/ForeachLoopMetadata.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/Math/IR/Math.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Pass/PassManager.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/Compiler.h"
#include "llvm/Support/SaveAndRestore.h"
#include "llvm/Support/raw_ostream.h"

#include <cmath>
#include <functional>
#include <limits>
#include <vector>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMLOWERUNITPASS
#include "talos/Conversion/Passes.h.inc"

namespace {

using namespace talos::simlowering;

constexpr bool sameEventRegionEncoding(ir::EventRegion source,
                                       sim::EventRegion target) {
  return static_cast<uint32_t>(source) == static_cast<uint32_t>(target);
}

static std::optional<unsigned> getOverrideBitWidth(Type type) {
  return analysis::getSimulationStorageBitWidth(type);
}

static_assert(sameEventRegionEncoding(ir::EventRegion::Preponed,
                                      sim::EventRegion::Preponed) &&
                  sameEventRegionEncoding(ir::EventRegion::PreActive,
                                          sim::EventRegion::PreActive) &&
                  sameEventRegionEncoding(ir::EventRegion::Active,
                                          sim::EventRegion::Active) &&
                  sameEventRegionEncoding(ir::EventRegion::Inactive,
                                          sim::EventRegion::Inactive) &&
                  sameEventRegionEncoding(ir::EventRegion::PreNBA,
                                          sim::EventRegion::PreNBA) &&
                  sameEventRegionEncoding(ir::EventRegion::NBA,
                                          sim::EventRegion::NBA) &&
                  sameEventRegionEncoding(ir::EventRegion::PostNBA,
                                          sim::EventRegion::PostNBA) &&
                  sameEventRegionEncoding(ir::EventRegion::PreObserved,
                                          sim::EventRegion::PreObserved) &&
                  sameEventRegionEncoding(ir::EventRegion::Observed,
                                          sim::EventRegion::Observed) &&
                  sameEventRegionEncoding(ir::EventRegion::PostObserved,
                                          sim::EventRegion::PostObserved) &&
                  sameEventRegionEncoding(ir::EventRegion::Reactive,
                                          sim::EventRegion::Reactive) &&
                  sameEventRegionEncoding(ir::EventRegion::ReInactive,
                                          sim::EventRegion::ReInactive) &&
                  sameEventRegionEncoding(ir::EventRegion::PreReNBA,
                                          sim::EventRegion::PreReNBA) &&
                  sameEventRegionEncoding(ir::EventRegion::ReNBA,
                                          sim::EventRegion::ReNBA) &&
                  sameEventRegionEncoding(ir::EventRegion::PostReNBA,
                                          sim::EventRegion::PostReNBA) &&
                  sameEventRegionEncoding(ir::EventRegion::PrePostponed,
                                          sim::EventRegion::PrePostponed) &&
                  sameEventRegionEncoding(ir::EventRegion::Postponed,
                                          sim::EventRegion::Postponed),
              "Talos and simulation event-region enums must stay in lockstep");

// Simulation enum values are serialized directly into the sole runtime ABI.
static_assert(static_cast<uint32_t>(sim::ElementKind::Bits) ==
              TALOS_RT_ELEMENT_BITS);
static_assert(static_cast<uint32_t>(sim::ElementKind::Logic) ==
              TALOS_RT_ELEMENT_LOGIC);
static_assert(static_cast<uint32_t>(sim::ElementKind::Real) ==
              TALOS_RT_ELEMENT_REAL);
static_assert(static_cast<uint32_t>(sim::ElementKind::ClassHandle) ==
              TALOS_RT_ELEMENT_CLASS_HANDLE);
static_assert(static_cast<uint32_t>(sim::ElementKind::String) ==
              TALOS_RT_ELEMENT_STRING);
static_assert(static_cast<uint32_t>(sim::ElementKind::ContainerHandle) ==
              TALOS_RT_ELEMENT_CONTAINER_HANDLE);
static_assert(static_cast<uint32_t>(sim::ElementKind::Aggregate) ==
              TALOS_RT_ELEMENT_AGGREGATE);
static_assert(static_cast<uint32_t>(sim::ElementKind::Event) ==
              TALOS_RT_ELEMENT_EVENT);
static_assert(static_cast<uint32_t>(sim::ElementFlags::FourState) ==
              TALOS_RT_ELEMENT_FOUR_STATE);
static_assert(static_cast<uint32_t>(sim::ElementFlags::Signed) ==
              TALOS_RT_ELEMENT_SIGNED);
static_assert(static_cast<uint32_t>(sim::ContainerKind::DynamicArray) ==
              TALOS_RT_CONTAINER_DYNAMIC_ARRAY);
static_assert(static_cast<uint32_t>(sim::ContainerKind::Queue) ==
              TALOS_RT_CONTAINER_QUEUE);
static_assert(static_cast<uint32_t>(sim::AssocKeyKind::Unsigned) ==
              TALOS_RT_ASSOC_KEY_UNSIGNED);
static_assert(static_cast<uint32_t>(sim::AssocKeyKind::Signed) ==
              TALOS_RT_ASSOC_KEY_SIGNED);
static_assert(static_cast<uint32_t>(sim::AssocKeyKind::String) ==
              TALOS_RT_ASSOC_KEY_STRING);
static_assert(static_cast<uint32_t>(sim::AssocKeyKind::Class) ==
              TALOS_RT_ASSOC_KEY_CLASS);
static_assert(static_cast<uint32_t>(sim::AssocKeyKind::Process) ==
              TALOS_RT_ASSOC_KEY_PROCESS);
static_assert(static_cast<uint32_t>(sim::AssocKeyKind::Wildcard) ==
              TALOS_RT_ASSOC_KEY_WILDCARD);
static_assert(static_cast<uint32_t>(sim::AssocKeyKind::Element) ==
              TALOS_RT_ASSOC_KEY_ELEMENT);
static_assert(static_cast<uint32_t>(sim::RandomDistribution::Uniform) ==
              TALOS_RT_DISTRIBUTION_UNIFORM);
static_assert(static_cast<uint32_t>(sim::RandomDistribution::Normal) ==
              TALOS_RT_DISTRIBUTION_NORMAL);
static_assert(static_cast<uint32_t>(sim::RandomDistribution::Exponential) ==
              TALOS_RT_DISTRIBUTION_EXPONENTIAL);
static_assert(static_cast<uint32_t>(sim::RandomDistribution::Poisson) ==
              TALOS_RT_DISTRIBUTION_POISSON);
static_assert(static_cast<uint32_t>(sim::RandomDistribution::ChiSquare) ==
              TALOS_RT_DISTRIBUTION_CHI_SQUARE);
static_assert(static_cast<uint32_t>(sim::RandomDistribution::T) ==
              TALOS_RT_DISTRIBUTION_T);
static_assert(static_cast<uint32_t>(sim::RandomDistribution::Erlang) ==
              TALOS_RT_DISTRIBUTION_ERLANG);
static_assert(static_cast<uint32_t>(sim::StochasticQueueAction::Initialize) ==
              TALOS_RT_STOCHASTIC_QUEUE_INITIALIZE);
static_assert(static_cast<uint32_t>(sim::StochasticQueueAction::Add) ==
              TALOS_RT_STOCHASTIC_QUEUE_ADD);
static_assert(static_cast<uint32_t>(sim::StochasticQueueAction::Remove) ==
              TALOS_RT_STOCHASTIC_QUEUE_REMOVE);
static_assert(static_cast<uint32_t>(sim::StochasticQueueAction::Full) ==
              TALOS_RT_STOCHASTIC_QUEUE_FULL);
static_assert(static_cast<uint32_t>(sim::StochasticQueueAction::Exam) ==
              TALOS_RT_STOCHASTIC_QUEUE_EXAM);

static uint64_t stableTypeID(Type type, uint32_t descriptorFlags = 0) {
  return sim::getStableStorageTypeID(type, descriptorFlags);
}

FailureOr<simlowering::ContainerElementDescriptor>
describeContainerElementImpl(Type type, Location location) {
  if (std::optional<sim::ElementDescriptor> descriptor =
          sim::getElementDescriptor(type))
    return *descriptor;
  if (!sim::isAggregateType(type)) {
    if (!sim::getPackedScalarType(type))
      emitError(location)
          << "dynamic-array element type has no canonical container ABI: "
          << type;
    return failure();
  }
  std::optional<uint64_t> width = sim::getProvenanceSpan(type);
  emitError(location) << (width && *width
                              ? "dynamic-array aggregate element has no "
                                "canonical trace layout: "
                              : "dynamic-array aggregate element has no "
                                "canonical layout: ")
                      << type;
  return failure();
}

} // namespace

/// Read bit `bit` of a packed value.
static Value extractBit(OpBuilder &builder, Location location, Value value,
                        uint64_t bit) {
  if (isa<sim::LogicType>(value.getType()))
    return sim::SimLogicExtractOp::create(
        builder, location, sim::LogicType::get(builder.getContext(), 1), value,
        bit);
  if (bit != 0)
    value = arith::ShRUIOp::create(
        builder, location, value,
        arith::ConstantOp::create(
            builder, location, value.getType(),
            builder.getIntegerAttr(value.getType(), bit)));
  if (cast<IntegerType>(value.getType()).getWidth() != 1)
    value =
        arith::TruncIOp::create(builder, location, builder.getI1Type(), value);
  return value;
}

/// The edges of one bit between two values of a module path source.
struct BitTransition {
  Value posedge;
  Value negedge;
};

/// Classify the transition of bit `bit` from `previous` to `current`
/// (IEEE 1800-2023 Table 9-2).
static BitTransition classifyBitTransition(OpBuilder &builder,
                                           Location location, Value previous,
                                           Value current, uint64_t bit) {
  Value previousBit = extractBit(builder, location, previous, bit);
  Value currentBit = extractBit(builder, location, current, bit);
  auto both = [&](Value lhs, Value rhs) -> Value {
    return arith::AndIOp::create(builder, location, lhs, rhs);
  };
  auto either = [&](Value lhs, Value rhs) -> Value {
    return arith::OrIOp::create(builder, location, lhs, rhs);
  };
  Value one = arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                        builder.getBoolAttr(true));
  auto invert = [&](Value value) -> Value {
    return arith::XOrIOp::create(builder, location, value, one);
  };
  if (!isa<sim::LogicType>(currentBit.getType())) {
    Value posedge = both(invert(previousBit), currentBit);
    return {posedge, both(previousBit, invert(currentBit))};
  }
  auto is = [&](Value value, bool symbol) -> Value {
    Value constant = sim::SimLogicConstantOp::create(
        builder, location, value.getType(),
        builder.getIntegerAttr(builder.getI1Type(), symbol),
        builder.getIntegerAttr(builder.getI1Type(), 0));
    return sim::SimLogicCompareOp::create(
        builder, location, builder.getI1Type(), sim::CompareKind::CaseEq, value,
        constant);
  };
  Value oldZero = is(previousBit, false);
  Value oldOne = is(previousBit, true);
  Value newZero = is(currentBit, false);
  Value newOne = is(currentBit, true);
  Value oldUnknown = invert(either(oldZero, oldOne));
  Value fromZero = both(oldZero, invert(newZero));
  Value posedge = either(fromZero, both(oldUnknown, newOne));
  Value fromOne = both(oldOne, invert(newOne));
  return {posedge, either(fromOne, both(oldUnknown, newZero))};
}

/// Whether bit `bit` differs between `previous` and `current`.
static Value classifyBitChange(OpBuilder &builder, Location location,
                               Value previous, Value current, uint64_t bit) {
  Value previousBit = extractBit(builder, location, previous, bit);
  Value currentBit = extractBit(builder, location, current, bit);
  if (isa<sim::LogicType>(currentBit.getType()))
    return sim::SimLogicCompareOp::create(
        builder, location, builder.getI1Type(), sim::CompareKind::CaseNe,
        previousBit, currentBit);
  return arith::XOrIOp::create(builder, location, previousBit, currentBit);
}

namespace simlowering {

uint64_t getStableTypeID(Type type, uint32_t descriptorFlags) {
  return stableTypeID(type, descriptorFlags);
}

FailureOr<ContainerElementDescriptor>
describeContainerElement(Type type, Location location) {
  return describeContainerElementImpl(type, location);
}

UnitLowering::UnitLowering(sim::SimFuncOp function,
                           const UnitLoweringInputs &loweringInputs)
    : UnitLowering(function, loweringInputs,
                   function->getParentOfType<sim::SimDesignOp>(), {}) {}

UnitLoweringInputs::CodeUnit UnitLowering::getCodeUnit() {
  if (outlinedDeclaration)
    return {outlinedDeclaration.getScopeId(),
            outlinedDeclaration.getHierarchicalName()};
  auto found = snapshot.codeUnits.find(function.getCodeUnitId().value_or(0));
  if (found != snapshot.codeUnits.end())
    return found->second;
  // Standalone IR may omit a code unit declaration.
  return {0, function.getSymName()};
}

uint64_t UnitLowering::getOutlinedUseID(uint64_t id, std::string &hierarchy) {
  unsigned use = outlinedUses[id]++;
  if (use)
    hierarchy += (Twine(".$use.") + Twine(use)).str();
  return use || repeatedUse ? stableCodeUnitID(hierarchy) : id;
}

UnitLowering::UnitLowering(sim::SimFuncOp function,
                           const UnitLoweringInputs &loweringInputs,
                           sim::SimDesignOp design,
                           sim::SimCodeUnitDeclOp declaration)
    : function(function), loweringInputs(loweringInputs), designOp(design),
      snapshot(loweringInputs.getDesign(design)),
      outlinedDeclaration(declaration), builder(function.getContext()),
      current(&function.getBody().front()) {
  builder.setInsertionPointToStart(current);
  if (auto argument = sim::get<sim::metadata::ThisArgument>(function)) {
    uint64_t index = argument.getValue().getZExtValue();
    if (index < function.getNumArguments())
      thisObject = function.getBody().front().getArgument(index);
    else
      invalidBindings = true;
  }
  if (function.getEntryKind() == sim::EntryKind::Task)
    if (auto targetID = sim::get<sim::metadata::ControlTargetId>(function))
      taskControlActivation =
          sim::SimControlEnterOp::create(builder, function.getLoc(), targetID);
  enterVPIRootFrame();
  // The return variable is an activation-local binding for an automatic
  // function and a captured descriptor for a static one, so the unit names it
  // rather than leaving the binding walk below to discover it.
  if (auto path = sim::get<sim::metadata::ReturnVariablePath>(function))
    returnPath = path.getValue().str();
  auto bindings = sim::get<sim::metadata::Bindings>(function);
  if (auto inherited = function->getAttrOfType<ArrayAttr>("inherited_controls"))
    for (Attribute attribute : inherited) {
      auto entry = dyn_cast<DictionaryAttr>(attribute);
      auto path = entry ? entry.getAs<StringAttr>("path") : StringAttr{};
      auto id = entry ? entry.getAs<IntegerAttr>("id") : IntegerAttr{};
      if (path && id)
        inheritedControlIDs[path.getValue()] = id.getValue().getZExtValue();
    }
  if (!bindings)
    return;
  for (Attribute attr : bindings)
    if (auto local = dyn_cast<sim::LocalBindingAttr>(attr))
      if (local.getVpiLocal())
        vpiLocalDeclarations[local.getPath().getValue()] = local.getVpiLocal();
  llvm::StringSet<> subroutineLocals;
  const bool isSubroutineUnit =
      function.getEntryKind() == sim::EntryKind::Function ||
      function.getEntryKind() == sim::EntryKind::Task;
  const bool trackSubroutineLocals =
      isSubroutineUnit &&
      llvm::any_of(bindings, [](Attribute attr) {
        return isa<sim::DescriptorBindingAttr>(attr);
      });
  llvm::StringMap<semantic::SVVariableDeclStatementOp> initializedLocals;
  function.walk([&](semantic::SVVariableDeclStatementOp declaration) {
    if (trackSubroutineLocals)
      subroutineLocals.insert(declaration.getReferencedPath());
    if (!getChildren(declaration).empty())
      initializedLocals.try_emplace(declaration.getReferencedPath(),
                                    declaration);
  });
  // A formal whose binding declines copy-in keeps whatever its shared location
  // already holds. The formal-local binding is seen before the descriptor
  // binding that names that location, so record the decision on the way past.
  llvm::StringSet<> withoutCopyIn;
  // IEEE 1800-2023 4.4.2.9, 13.3.1, 13.4.2: a read-only postponed evaluation
  // needs private copies of a static subroutine's formals, locals, and return
  // variable, never of design variables outside the subroutine.
  SmallVector<int64_t> staticArguments;
  for (Attribute attr : bindings) {
    if (auto descriptor = dyn_cast<sim::DescriptorBindingAttr>(attr)) {
      StringRef path = descriptor.getPath().getValue();
      Value storage = sim::SimContextStorageOp::create(
          builder, function.getLoc(), descriptor.getType(),
          function.getBody().front().getArgument(0),
          descriptor.getDescriptor());
      Value local = isSubroutineUnit ? values.lookup(path) : Value{};
      if (local && local != storage && isa<sim::RefType>(local.getType()) &&
          local.getType() == storage.getType()) {
        if (!llvm::is_contained(staticArguments, descriptor.getDescriptor()))
          staticArguments.push_back(descriptor.getDescriptor());
        if (!withoutCopyIn.contains(path)) {
          Value initial = sim::SimRefLoadOp::create(
              builder, function.getLoc(),
              cast<sim::RefType>(local.getType()).getElementType(), local);
          sim::SimRefStoreOp::create(builder, function.getLoc(), initial,
                                     storage);
        }
      } else if (isSubroutineUnit &&
                 (subroutineLocals.contains(path) || path == returnPath)) {
        if (!llvm::is_contained(staticArguments, descriptor.getDescriptor()))
          staticArguments.push_back(descriptor.getDescriptor());
      }
      values[path] = storage;
      lvalues[path] = storage;
      descriptorIDs[path] = descriptor.getDescriptor();
      continue;
    }
    if (auto argument = dyn_cast<sim::ArgumentBindingAttr>(attr)) {
      StringRef path = argument.getPath().getValue();
      Value value =
          function.getBody().front().getArgument(argument.getArgument());
      if (argument.getKind() == sim::UnitArgumentKind::CopyOutDestination) {
        copyOutDestinations[path] = value;
        continue;
      }
      if (argument.getKind() == sim::UnitArgumentKind::FormalLocal) {
        Value local = sim::SimRefAllocOp::create(
            builder, function.getLoc(),
            sim::RefType::get(function.getContext(), value.getType()), value);
        values[path] = local;
        lvalues[path] = local;
        if (argument.getVpiLocal())
          vpiLocalDeclarations[path] = argument.getVpiLocal();
        bindVPILocal(argument.getVpiLocal(), local, function.getLoc());
        if (argument.getCopyOut())
          copyOutPaths.push_back(path.str());
        if (!argument.getCopyIn())
          withoutCopyIn.insert(path);
        continue;
      }
      if (argument.getKind() == sim::UnitArgumentKind::LValueOnly) {
        if (auto bank = function.getArgAttrOfType<IntegerAttr>(
                argument.getArgument(),
                sim::metadata::StrengthDriverBank::getNameStr())) {
          if (bank.getValue().isNegative() ||
              bank.getValue().getActiveBits() > 1 ||
              !isa<sim::DriverType>(value.getType())) {
            function.emitError()
                << "conditional-gate driver has an invalid strength bank";
            invalidBindings = true;
          } else {
            unsigned index = bank.getValue().getZExtValue();
            strengthDriverLvalues[path][index] = value;
            if (IntegerAttr node = argument.getLvalueNode())
              strengthNodeLvalues[node.getValue().getZExtValue()][index] =
                  value;
          }
        }
        lvalues[path] = value;
        if (IntegerAttr node = argument.getLvalueNode())
          nodeLvalues[node.getValue().getZExtValue()] = value;
        continue;
      }
      if (function.getEntryKind() == sim::EntryKind::Task) {
        Value local = values.lookup(path);
        if (local && local != value && isa<sim::RefType>(local.getType()) &&
            local.getType() == value.getType()) {
          // An output formal is never copied in (IEEE 1800-2017 13.5.2), so
          // the shared location keeps the value the previous call left in it
          // instead of taking whatever the caller passed for it.
          if (argument.getCopyIn()) {
            Value initial = sim::SimRefLoadOp::create(
                builder, function.getLoc(),
                cast<sim::RefType>(local.getType()).getElementType(), local);
            sim::SimRefStoreOp::create(builder, function.getLoc(), initial,
                                       value);
          }
          // A static task formal is backed by its descriptor after copy-in.
          // Keep reads and writes on that same storage; otherwise reads use
          // the descriptor while assignments continue updating the discarded
          // activation-local reference.
          lvalues[path] = value;
        }
      }
      values[path] = value;
      if (auto descriptor = function.getArgAttrOfType<IntegerAttr>(
              argument.getArgument(),
              sim::metadata::DescriptorId::getNameStr()))
        descriptorIDs[path] = descriptor.getValue().getZExtValue();
      if (isa<sim::RefType, sim::ArgumentRefType, sim::NetType,
              sim::DriverType>(value.getType()))
        lvalues.try_emplace(path, value);
      continue;
    }
    if (auto driver = dyn_cast<sim::DriverBindingAttr>(attr)) {
      nodeLvalues[driver.getLvalueNode()] = getVirtualInterfaceHandle(
          driver.getDescriptor(), driver.getType(), function.getLoc());
      continue;
    }
    if (auto constant = dyn_cast<sim::ConstantBindingAttr>(attr)) {
      FailureOr<Value> value = sim::materializeFrozenConstant(
          builder, function.getLoc(), constant.getValue());
      if (failed(value)) {
        function.emitError() << "cannot materialize frozen constant binding '"
                             << constant.getPath().getValue() << "'";
        invalidBindings = true;
        continue;
      }
      values[constant.getPath().getValue()] = *value;
      continue;
    }
    auto localBinding = dyn_cast<sim::LocalBindingAttr>(attr);
    if (!localBinding) {
      invalidBindings = true;
      continue;
    }
    StringRef path = localBinding.getPath().getValue();
    Type type = localBinding.getType();
    bool declarationAllocated =
        localBinding.getAutomatic() ||
        (hasVPIFrameInstrumentation() && localBinding.getVpiLocal() &&
         !localBinding.getIsReturn());
    // The declaration expression replaces the default value before an
    // explicitly initialized local becomes visible. In particular, 6.17
    // says `event alias = source` aliases `source`; creating another event as
    // an unused placeholder would consume a synchronization object that the
    // declaration never denotes.
    // Automatic declarations allocate their event at the declaration on each
    // block entry. This entry-block value carries only the initial type.
    // The same holds for the containers that a type's members start with.
    bool replaced = declarationAllocated && !localBinding.getIsReturn();
    Value initial;
    if (isa<sim::EventType>(type) &&
        (initializedLocals.contains(path) || replaced))
      initial = sim::SimEventNullOp::create(builder, function.getLoc(), type);
    else if (replaced && holdsContainerDefault(type))
      initial =
          sim::SimAggregateDefaultOp::create(builder, function.getLoc(), type);
    else if (auto declaration = initializedLocals.lookup(path);
             declaration && holdsContainerDefault(type))
      initial =
          createDefaultBeforeInitializers(declaration, type, function.getLoc());
    else
      initial = createDefaultValue(builder, function.getLoc(), type);
    if (!initial) {
      function.emitError() << "cannot initialize local binding '" << path
                           << "' of type " << type;
      invalidBindings = true;
      continue;
    }
    localDefaults[path] = initial;
    bool isReturn = localBinding.getIsReturn();
    if (isReturn)
      returnPath = path.str();
    // With reflection enabled, a source automatic must be allocated after
    // its exact lexical scope has entered, even when ordinary function
    // lowering would otherwise keep it as an entry-block promotable cell.
    if (declarationAllocated) {
      automaticLocals.insert(path);
      // Pattern variables have statement-execution lifetime rather than
      // function-activation lifetime. Their references are allocated by
      // lowerPattern at the point where the capture occurs so overlapping
      // loop iterations and detached forks retain independent snapshots.
      if (localBinding.getPatternVariable())
        continue;
      // Compiler-generated function return variables have no declaration
      // statement at which to allocate their activation-local storage.
      if (isReturn) {
        Value local = sim::SimRefAllocOp::create(
            builder, function.getLoc(),
            sim::RefType::get(function.getContext(), type), initial);
        values[path] = local;
        lvalues[path] = local;
        bindVPILocal(localBinding.getVpiLocal(), local, function.getLoc());
      }
      continue;
    }
    Value local = sim::SimRefAllocOp::create(
        builder, function.getLoc(),
        sim::RefType::get(function.getContext(), type), initial);
    values[path] = local;
    lvalues[path] = local;
    bindVPILocal(localBinding.getVpiLocal(), local, function.getLoc());
  }
  if (!staticArguments.empty())
    sim::set<sim::metadata::StaticArguments>(
        function, builder.getDenseI64ArrayAttr(staticArguments));
}

void UnitLowering::bindVPILocal(FlatSymbolRefAttr declaration, Value reference,
                                Location location) {
  if (!declaration || !hasVPIFrameInstrumentation())
    return;
  sim::SimVPIFrameBindOp::create(builder, location,
                                 function.getBody().front().getArgument(0),
                                 reference, declaration);
  registerVPIObservedRef(reference);
}

bool UnitLowering::hasVPIFrameInstrumentation() const {
  return sim::has<sim::metadata::VpiFrameInstrumentation>(function);
}

void UnitLowering::registerVPIObservedRef(Value reference) {
  assert(hasVPIFrameInstrumentation() && !vpiFrameScopes.empty() &&
         "an observed local requires its exact live lexical frame");
  auto &references = vpiFrameScopes.back().observedRefs;
  if (!llvm::is_contained(references, reference))
    references.push_back(reference);
}

void UnitLowering::enterVPIRootFrame() {
  if (!hasVPIFrameInstrumentation())
    return;
  auto id = function.getCodeUnitId();
  if (!id || function.getNumArguments() == 0 ||
      !isa<sim::ContextType>(function.getArgument(0).getType())) {
    function.emitError(
        "VPI frame instrumentation requires an exact code unit and context");
    invalidBindings = true;
    return;
  }
  Value context = function.getBody().front().getArgument(0);
  Value activation;
  if (function.getEntryKind() == sim::EntryKind::Function ||
      function.getEntryKind() == sim::EntryKind::Task)
    activation = sim::SimVPIFrameEnterPreparedOp::create(
        builder, function.getLoc(), context, builder.getI64IntegerAttr(*id),
        builder.getBoolAttr(function.getEntryKind() == sim::EntryKind::Task));
  else
    activation = sim::SimVPIFrameEnterOp::create(
        builder, function.getLoc(), context, builder.getI64IntegerAttr(*id),
        IntegerAttr{});
  vpiFrameScopes.push_back({activation, {}});
}

bool UnitLowering::enterVPIStatementFrame(Operation *statement) {
  if (!hasVPIFrameInstrumentation())
    return false;
  auto id = sim::get<sim::metadata::VpiStatementId>(statement);
  if (!id)
    return false;
  // A declaration loop's implicit source wrapper owns the activation so its
  // variables are bound before initialization. The loop shares its identity.
  if (isa<semantic::SVForLoopStatementOp, semantic::SVForeachLoopStatementOp>(
          statement)) {
    Operation *parent = statement->getParentOp();
    if (isa_and_nonnull<semantic::SVStatementListOp>(parent))
      parent = parent->getParentOp();
    if (auto block = dyn_cast_or_null<semantic::SVBlockStatementOp>(parent);
        block && block.getIsImplicitLoopScope() &&
        sim::get<sim::metadata::VpiStatementId>(block) == id)
      return false;
  }
  auto metadata =
      loweringInputs.getVPIStatement(designOp, id.getValue().getZExtValue());
  if (!metadata || !metadata->isScope)
    return false;
  Value activation = sim::SimVPIFrameEnterOp::create(
      builder, getSemanticLocation(statement),
      function.getBody().front().getArgument(0),
      builder.getI64IntegerAttr(*function.getCodeUnitId()), id);
  vpiFrameScopes.push_back({activation, {}});
  return true;
}

void UnitLowering::emitVPIFrameLeaves(size_t first, Location location) {
  for (const VPIFrameScope &scope :
       llvm::reverse(ArrayRef(vpiFrameScopes).drop_front(first)))
    sim::SimVPIFrameLeaveOp::create(builder, location,
                                    function.getBody().front().getArgument(0),
                                    scope.activation, scope.observedRefs);
}

SmallVector<Value> UnitLowering::getVPIObservedRefs(size_t first) const {
  SmallVector<Value> result;
  for (const auto &scope : ArrayRef(vpiFrameScopes).drop_front(first))
    for (Value reference : scope.observedRefs)
      if (!llvm::is_contained(result, reference))
        result.push_back(reference);
  return result;
}

void UnitLowering::emitVPICheckpoint(Operation *statement) {
  if (!hasVPIFrameInstrumentation())
    return;
  auto id = sim::get<sim::metadata::VpiStatementId>(statement);
  sim::SimVPIFrameCheckpointOp::create(
      builder, getSemanticLocation(statement),
      function.getBody().front().getArgument(0),
      id ? id : builder.getI64IntegerAttr(0));
}

void UnitLowering::ensureVirtualInterfaceInventory() {
  if (virtualInterfaceInventoryReady)
    return;
  virtualInterfaceInventoryReady = true;

  DenseMap<uint64_t, StringAttr> interfaceScopes;
  for (auto *operation : snapshot.interfaceMembers)
    if (auto scope = dyn_cast<sim::SimScopeDeclOp>(operation)) {
      if (StringAttr identity = scope.getInterfaceTypeAttr()) {
        interfaceScopes[scope.getId()] = identity;
        virtualInterfaceInstanceTypes.insert(identity.getValue());
      }
    }

  auto memberKey = [](StringRef identity, StringRef member) {
    return (Twine(identity) + "\n" + member).str();
  };
  for (auto *operation : snapshot.interfaceMembers) {
    if (auto scope = dyn_cast<sim::SimScopeDeclOp>(operation)) {
      StringAttr identity = scope.getInterfaceTypeAttr();
      std::optional<uint64_t> parent = scope.getParent();
      if (identity && parent) {
        auto parentScope = interfaceScopes.find(*parent);
        if (parentScope != interfaceScopes.end()) {
          auto member =
              sim::get<sim::metadata::VirtualInterfaceParentMember>(scope);
          if (member) {
            std::string key = (Twine(memberKey(parentScope->second.getValue(),
                                               member.getValue())) +
                               "\n" + identity.getValue())
                                  .str();
            virtualInterfaceInstanceMembers[key].push_back(
                {*parent, scope.getId()});
          }
        }
      }
      auto ports = sim::get<sim::metadata::VirtualInterfacePorts>(scope);
      if (identity && ports)
        for (auto port : ports.getAsRange<sim::VirtualInterfacePortAttr>()) {
          uint64_t storage = port.getDescriptor();
          Type type = snapshot.storageTypes.lookup(storage);
          if (ArrayRef<int64_t> indices = port.getIndices(); !indices.empty()) {
            for (int64_t index : indices)
              type = type ? sim::getAggregateElementType(type, index) : Type{};
            uint64_t view = UINT64_MAX - virtualInterfacePortViews.size() - 2;
            virtualInterfacePortViews[view] = {storage,
                                               llvm::to_vector<2>(indices)};
            storage = view;
          }
          virtualInterfaceStorageTypes[storage] = type;
          virtualInterfaceStorageMembers[memberKey(identity.getValue(),
                                                   port.getMember().getValue())]
              .push_back({scope.getId(), storage});
        }
      auto events = sim::get<sim::metadata::VirtualInterfaceClockEvents>(scope);
      if (!identity || !events)
        continue;
      for (auto event : events.getAsRange<sim::VirtualInterfaceEventAttr>())
        virtualInterfaceEventMembers[memberKey(identity.getValue(),
                                               event.getMember().getValue())]
            .push_back({scope.getId(), event.getDescriptor()});
      continue;
    }
    if (auto storage = dyn_cast<sim::SimStorageDeclOp>(operation)) {
      virtualInterfaceStorageTypes[storage.getId()] = storage.getType();
      auto scope = interfaceScopes.find(storage.getScopeId());
      StringAttr member =
          sim::get<sim::metadata::VirtualInterfaceMember>(storage);
      if (scope != interfaceScopes.end() && member)
        virtualInterfaceStorageMembers[memberKey(scope->second.getValue(),
                                                 member.getValue())]
            .push_back({storage.getScopeId(), storage.getId()});
      continue;
    }
    if (auto net = dyn_cast<sim::SimNetDeclOp>(operation)) {
      virtualInterfaceNetTypes[net.getId()] = net.getType();
      auto scope = interfaceScopes.find(net.getScopeId());
      StringAttr member = sim::get<sim::metadata::VirtualInterfaceMember>(net);
      if (scope != interfaceScopes.end() && member)
        virtualInterfaceNetMembers[memberKey(scope->second.getValue(),
                                             member.getValue())]
            .push_back({net.getScopeId(), net.getId()});
      continue;
    }
    // A port connection may merge the net with the one outside: it is then
    // another name of that net.
    if (auto net = dyn_cast<sim::SimVPINetIdentityDeclOp>(operation)) {
      virtualInterfaceNetTypes[net.getBackingNetId()] = net.getType();
      auto scope = interfaceScopes.find(net.getScopeId());
      StringAttr member = sim::get<sim::metadata::VirtualInterfaceMember>(net);
      if (scope != interfaceScopes.end() && member)
        virtualInterfaceNetMembers[memberKey(scope->second.getValue(),
                                             member.getValue())]
            .push_back({net.getScopeId(), net.getBackingNetId()});
      continue;
    }
    if (auto driver = dyn_cast<sim::SimDriverDeclOp>(operation)) {
      auto scope = interfaceScopes.find(driver.getScopeId());
      StringAttr member =
          sim::get<sim::metadata::VirtualInterfaceMember>(driver);
      StringAttr output =
          sim::get<sim::metadata::VirtualInterfaceClockingOutput>(driver);
      if (scope != interfaceScopes.end() && member && output) {
        std::string key =
            (Twine(memberKey(scope->second.getValue(), member.getValue())) +
             "\n" + output.getValue())
                .str();
        virtualInterfaceDriverMembers[key].push_back(
            {driver.getScopeId(), driver.getId()});
      }
    }
  }
}

// One design-precision tick, in femtoseconds. Simulation time is counted in
// these ticks, so a duration that IEEE 1800-2017 states in a scope's own time
// units -- a clocking skew, per 14.4 -- has to be divided by this to become a
// delay the scheduler can use.
FailureOr<uint64_t>
UnitLowering::designTimePrecisionFemtoseconds(Location location) {
  auto design = designOp;
  IntegerAttr precisionFs = design ? design.getTimePrecisionFsAttr() : nullptr;
  if (!precisionFs || !precisionFs.getValue().isStrictlyPositive())
    return emitError(location) << "design has no frozen time precision",
           failure();
  return precisionFs.getValue().getZExtValue();
}

Block *UnitLowering::addBlock() {
  Block *block = new Block();
  function.getBody().push_back(block);
  return block;
}

std::optional<Value> UnitLowering::findClockingOccurrence(
    Block *block,
    llvm::function_ref<bool(const ClockingOccurrence &)> matches) const {
  // Every path into the block must come from an occurrence with the same
  // predicate. Visit each block once: a block reached again on another path
  // has already contributed its occurrences.
  std::optional<Value> common;
  auto agree = [&](Value predicate) {
    if (common && *common != predicate)
      return false;
    common = predicate;
    return true;
  };
  enum class Visit { Open, Done };
  DenseMap<Block *, Visit> visits;
  std::function<bool(Block *)> reachesOccurrence = [&](Block *candidate) {
    // The back edge of a loop whose body is being lowered is still to come,
    // so not every path into its header is known yet.
    if (openLoopHeaders.contains(candidate))
      return false;
    if (auto occurrence = clockingEventContinuations.find(candidate);
        occurrence != clockingEventContinuations.end())
      return matches(occurrence->second) && agree(occurrence->second.predicate);
    if (timingBoundaryContinuations.contains(candidate))
      return false;
    // A backedge within the currently inspected predecessor SCC does not
    // introduce a new entry path. Its external predecessors decide whether
    // the whole zero-time loop remains in the clocking occurrence.
    auto [visit, first] = visits.try_emplace(candidate, Visit::Open);
    if (!first)
      return visit->second == Visit::Done || agree(Value{});
    auto predecessors = candidate->getPredecessors();
    if (predecessors.empty())
      return false;
    for (Block *predecessor : predecessors) {
      // Only entry to a control boundary's body is immediate. A disable
      // resumes at its exit (IEEE 1800-2023 9.6.2), possibly in a later
      // time step, just as a join or a task call may resume later.
      Operation *terminator = predecessor->getTerminator();
      if (terminator && sim::isSuspensionOp(terminator)) {
        auto boundary = dyn_cast<sim::SimControlBoundaryOp>(terminator);
        if (!boundary || candidate != boundary.getBody())
          return false;
      }
      if (!reachesOccurrence(predecessor))
        return false;
    }
    visits[candidate] = Visit::Done;
    return true;
  };
  if (!reachesOccurrence(block))
    return std::nullopt;
  return common;
}

/// Whether every occurrence of one edge of a signal is an occurrence of
/// another: an edge is a posedge or a negedge, and either changes the value
/// (IEEE 1800-2023 9.4.2).
static bool edgeImplies(sim::EdgeKind occurred, sim::EdgeKind expected) {
  if (occurred == expected || expected == sim::EdgeKind::Change)
    return true;
  return expected == sim::EdgeKind::Both && occurred != sim::EdgeKind::Change;
}

std::optional<Value>
UnitLowering::getCurrentClockingOccurrence(Block *block, Value clock,
                                           sim::EdgeKind edge,
                                           bool clockingBlockOnly) const {
  return findClockingOccurrence(
      block, [&](const ClockingOccurrence &occurrence) {
        if (occurrence.clock != clock)
          return false;
        // A clocking block event on the same clock is this clocking block's
        // event too when its edge is one of this block's edges (IEEE
        // 1800-2023 14.10, 14.16): an edge block's event at a posedge is not a
        // negedge block's. An event names no edge: its occurrence is the
        // event's.
        if (occurrence.fromClockingBlock)
          return isa<sim::EventType>(clock.getType()) ||
                 edgeImplies(occurrence.edge, edge);
        // A plain event control names a signal, not a clocking block, so it
        // stands in for the block's event only when it is the very same edge of
        // the very same signal.
        return !clockingBlockOnly && occurrence.edge == edge;
      });
}

bool UnitLowering::isWokenByClockingEventOnly(Block *block, Value clock,
                                              sim::EdgeKind edge) const {
  std::optional<Value> wake =
      findClockingOccurrence(block, [&](const ClockingOccurrence &occurrence) {
        return !occurrence.fromClockingBlock && occurrence.clock == clock &&
               occurrence.edge == edge;
      });
  return wake && !*wake;
}

void UnitLowering::setCurrent(Block *block) {
  current = block;
  builder.setInsertionPointToEnd(block);
}

void UnitLowering::beginSampledTick(Block *block) {
  // Not emplace(): with MSVC's library a nested struct with member
  // initializers is not default constructible inside its class.
  SampledTick tick;
  tick.begin = block;
  sampledTick = std::move(tick);
  setCurrent(block);
}

Type UnitLowering::getReferenceElementType(Value reference) const {
  if (auto type = dyn_cast<sim::RefType>(reference.getType()))
    return type.getElementType();
  if (auto type = dyn_cast<sim::ManagedRefType>(reference.getType()))
    return type.getElementType();
  if (auto type = dyn_cast<sim::ArgumentRefType>(reference.getType()))
    return type.getElementType();
  if (auto type = dyn_cast<sim::ReferencePathType>(reference.getType()))
    return type.getElementType();
  return {};
}

FailureOr<Value> UnitLowering::boxValue(Value value, Location location) {
  auto descriptor = describeContainerElement(value.getType(), location);
  if (failed(descriptor))
    return failure();
  Type arrayType =
      sim::DynamicArrayType::get(builder.getContext(), value.getType());
  Value one = arith::ConstantIntOp::create(builder, location, 1, 64);
  Value zero = arith::ConstantIntOp::create(builder, location, 0, 64);
  Value array = sim::SimContainerCreateOp::create(
      builder, location, arrayType, one, descriptor->typeID, descriptor->kind,
      descriptor->flags, descriptor->valueSize, descriptor->alignment,
      descriptor->bitWidth,
      builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
      builder.getDenseI32ArrayAttr(descriptor->traceKinds),
      sim::ContainerKind::DynamicArray, 0);
  sim::SimContainerWriteOp::create(builder, location, array, zero, value);
  bool nestedContainers = false;
  value.getType().walk([&](Type nested) {
    nestedContainers |=
        isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(nested);
  });
  // The runtime walks the canonical trace descriptor and recursively copies
  // sequential values. Class handles and immutable strings retain identity.
  // This also covers containers nested in tagged union payloads.
  if (nestedContainers)
    array =
        sim::SimContainerCloneOp::create(builder, location, arrayType, array);
  return array;
}

FailureOr<Value> UnitLowering::captureCoverageAggregate(Value value,
                                                        Location location) {
  FailureOr<Value> array = boxValue(value, location);
  if (failed(array))
    return failure();
  Value zero = arith::ConstantIntOp::create(builder, location, 0, 64);
  return sim::SimReferencePathIndexOp::create(
             builder, location,
             sim::ReferencePathType::get(builder.getContext(), value.getType()),
             function.getBody().front().getArgument(0), *array, zero, Value{})
      .getResult();
}

Value UnitLowering::cloneSequentialValue(Value value, Location location) {
  return sim::cloneSequentialValue(builder, location, value);
}

bool UnitLowering::holdsOwnSequentialContainers(Value value, unsigned holders) {
  if (!sim::containsSequentialContainer(value.getType()))
    return true;
  unsigned uses = 0;
  for (OpOperand &use : value.getUses()) {
    Operation *user = use.getOwner();
    if (isa<sim::SimContainerSizeOp>(user))
      continue;
    bool fills = false;
    if (auto write = dyn_cast<sim::SimContainerWriteOp>(user))
      fills = write.getContainer() == value && write.getValue() != value;
    else if (auto write = dyn_cast<sim::SimAssocWriteOp>(user))
      fills = write.getArray() == value && write.getValue() != value &&
              write.getKey() != value;
    else if (auto fallback = dyn_cast<sim::SimAssocSetDefaultOp>(user))
      fills = fallback.getArray() == value && fallback.getValue() != value;
    uses += !fills;
  }
  if (uses != holders)
    return false;
  Operation *definition = value.getDefiningOp();
  if (isa_and_nonnull<sim::SimContainerCreateOp, sim::SimAssocCreateOp,
                      sim::SimContainerCloneOp>(definition))
    return true;
  if (auto construct =
          dyn_cast_or_null<sim::SimAggregateConstructOp>(definition))
    return llvm::all_of(construct->getOperands(), [](Value operand) {
      return holdsOwnSequentialContainers(operand, 1);
    });
  return false;
}

Value UnitLowering::copyInitialValue(Value value, Location location) {
  // A declaration initializer is a procedural assignment (IEEE 1800-2023
  // 10.5) that assigns each element of an array (7.6), so the variable holds
  // its own copy of every queue, dynamic array and associative array the
  // initial value names: `int n[$] = q;` must not alias q, nor the elements
  // of `'{2{'{1}}}` one another (10.9.1: same as '{'{1}, '{1}}). A value
  // built here for the initializer alone is already the variable's own.
  if (holdsOwnSequentialContainers(value, 0))
    return value;
  return cloneSequentialValue(value, location);
}

void UnitLowering::recordContainerSource(Value container, Value source) {
  if (Value earlier = materializedContainerSources.lookup(source))
    source = earlier;
  materializedContainerSources.try_emplace(container, source);
}

FailureOr<Value> UnitLowering::ensureSequentialContainer(Value value,
                                                         Location location) {
  Type type = value.getType();
  Type elementType;
  sim::ContainerKind containerKind;
  uint64_t bound = 0;
  if (auto array = dyn_cast<sim::DynamicArrayType>(type)) {
    elementType = array.getElementType();
    containerKind = sim::ContainerKind::DynamicArray;
  } else if (auto queue = dyn_cast<sim::QueueType>(type)) {
    elementType = queue.getElementType();
    containerKind = sim::ContainerKind::Queue;
    bound = queue.getBound() ? queue.getBound() : UINT64_MAX;
  } else {
    return failure();
  }
  FailureOr<ContainerElementDescriptor> descriptor =
      describeContainerElement(elementType, location);
  if (failed(descriptor))
    return failure();
  Value isNull = sim::SimManagedIsNullOp::create(builder, location,
                                                 builder.getI1Type(), value);
  Block *create = addBlock();
  Block *resume = addBlock();
  resume->addArgument(type, location);
  cf::CondBranchOp::create(builder, location, isNull, create, ValueRange{},
                           resume, ValueRange{value});
  setCurrent(create);
  Value size = arith::ConstantOp::create(
      builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
  Value allocated = sim::SimContainerCreateOp::create(
      builder, location, type, size, descriptor->typeID, descriptor->kind,
      descriptor->flags, descriptor->valueSize, descriptor->alignment,
      descriptor->bitWidth,
      builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
      builder.getDenseI32ArrayAttr(descriptor->traceKinds), containerKind,
      bound);
  cf::BranchOp::create(builder, location, resume, ValueRange{allocated});
  setCurrent(resume);
  Value result = resume->getArgument(0);
  recordContainerSource(result, value);
  return result;
}

FailureOr<Value> UnitLowering::createAssocArray(sim::AssocArrayType type,
                                                Location location) {
  FailureOr<ContainerElementDescriptor> descriptor =
      describeContainerElement(type.getElementType(), location);
  if (failed(descriptor))
    return failure();
  // IEEE 1800-2023 7.8.5: besides strings, classes, processes and integral
  // types, any index type with an equality operator, such as an unpacked
  // structure or a dynamically sized array, indexes by value.
  std::optional<sim::AssocKeyLayout> key = sim::getAssocKeyLayout(type);
  if (!key) {
    emitError(location)
        << "associative array index type has no runtime key representation: "
        << type.getKeyType();
    return failure();
  }
  return sim::SimAssocCreateOp::create(
             builder, location, type, descriptor->typeID, descriptor->kind,
             descriptor->flags, descriptor->valueSize, descriptor->alignment,
             descriptor->bitWidth,
             builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
             builder.getDenseI32ArrayAttr(descriptor->traceKinds), key->kind,
             key->width)
      .getResult();
}

FailureOr<Value> UnitLowering::lowerAssocKey(Operation *node,
                                             sim::AssocArrayType array,
                                             Location location) {
  Type keyType = array.getKeyType();
  std::optional<unsigned> keyWidth;
  if (auto integral = dyn_cast<IntegerType>(keyType))
    keyWidth = integral.getWidth();
  else if (auto logic = dyn_cast<sim::LogicType>(keyType))
    keyWidth = logic.getWidth();
  // An index with an X or Z bit is invalid even when the cast to the index
  // type would drop it (7.8.4), so look through the implicit cast.
  Operation *written = node;
  auto conversion = dyn_cast<semantic::SVConversionExpressionOp>(node);
  auto implicit = node->getAttrOfType<BoolAttr>("is_implicit");
  if (keyWidth && conversion && implicit && implicit.getValue()) {
    SmallVector<Operation *> children = getChildren(conversion);
    FailureOr<Type> source = children.size() == 1
                                 ? getNormalizedSemanticType(children.front())
                                 : FailureOr<Type>(failure());
    if (succeeded(source) &&
        isa_and_nonnull<sim::LogicType>(sim::getPackedScalarType(*source)))
      written = children.front();
  }
  FailureOr<Value> key = lowerExpression(written);
  if (failed(key))
    return failure();
  auto logic = dyn_cast_or_null<sim::LogicType>(
      sim::getPackedScalarType(key->getType()));
  if (!keyWidth || !logic)
    return convert(*key, keyType, isSignedNode(written), location,
                   array.getSignedKey());
  FailureOr<Value> scalar = toPackedScalar(*key, location);
  if (failed(scalar))
    return failure();
  auto fourState = sim::LogicType::get(function.getContext(), *keyWidth);
  FailureOr<Value> converted =
      convert(*scalar, fourState, isSignedNode(written), location,
              array.getSignedKey());
  if (failed(converted) || logic.getWidth() <= *keyWidth)
    return converted;
  // The truncation to the key width must not drop an X or Z bit.
  Value invalid = createDefaultValue(builder, location, fourState);
  if (!invalid)
    return failure();
  return arith::SelectOp::create(builder, location,
                                 splitKnownBits(*scalar, location).second,
                                 *converted, invalid)
      .getResult();
}

FailureOr<Value> UnitLowering::ensureAssocArray(Value value,
                                                Location location) {
  auto type = dyn_cast<sim::AssocArrayType>(value.getType());
  if (!type)
    return failure();
  Value isNull = sim::SimManagedIsNullOp::create(builder, location,
                                                 builder.getI1Type(), value);
  Block *create = addBlock();
  Block *resume = addBlock();
  resume->addArgument(type, location);
  cf::CondBranchOp::create(builder, location, isNull, create, ValueRange{},
                           resume, ValueRange{value});
  setCurrent(create);
  FailureOr<Value> allocated = createAssocArray(type, location);
  if (failed(allocated))
    return failure();
  cf::BranchOp::create(builder, location, resume, ValueRange{*allocated});
  setCurrent(resume);
  Value result = resume->getArgument(0);
  recordContainerSource(result, value);
  return result;
}

FailureOr<std::pair<Value, Value>>
UnitLowering::traverseAssoc(Value array, Value key, int32_t direction,
                            bool endpoint, Location location) {
  auto type = dyn_cast<sim::AssocArrayType>(array.getType());
  if (!type || key.getType() != type.getKeyType() ||
      (direction != -1 && direction != 1))
    return failure();
  Value isNull = sim::SimManagedIsNullOp::create(builder, location,
                                                 builder.getI1Type(), array);
  Block *empty = addBlock();
  Block *present = addBlock();
  Block *resume = addBlock();
  resume->addArgument(type.getKeyType(), location);
  resume->addArgument(builder.getI1Type(), location);
  cf::CondBranchOp::create(builder, location, isNull, empty, ValueRange{},
                           present, ValueRange{});
  setCurrent(empty);
  Value falseValue = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(false));
  cf::BranchOp::create(builder, location, resume, ValueRange{key, falseValue});
  setCurrent(present);
  auto traversed = sim::SimAssocTraverseOp::create(
      builder, location, type.getKeyType(), builder.getI1Type(), array, key,
      static_cast<sim::AssocTraversalDirection>(
          static_cast<uint32_t>(direction)),
      endpoint);
  // An element key's dynamic members are the array's own; the traversed
  // index is a copy of them (IEEE 1800-2023 7.8.5 indices are values).
  cf::BranchOp::create(
      builder, location, resume,
      ValueRange{cloneSequentialValue(traversed.getResultKey(), location),
                 traversed.getSuccess()});
  setCurrent(resume);
  return std::pair<Value, Value>{resume->getArgument(0),
                                 resume->getArgument(1)};
}

bool UnitLowering::isSampledReference(Value reference) {
  if (currentValueReferences.contains(reference))
    return false;
  // A past or future value of an automatic variable is its current value
  // too, so a selection rooted at one is not sampled either.
  Value root = reference;
  while (Operation *view = root.getDefiningOp()) {
    if (!isa<sim::SimRefExtractOp, sim::SimRefDynExtractOp,
             sim::SimRefSubelementOp, sim::SimRefArrayElementOp,
             sim::SimNetExtractOp>(view))
      break;
    root = view->getOperand(0);
  }
  if (currentValueReferences.contains(root) ||
      root.getDefiningOp<sim::SimRefAllocOp>())
    return false;
  if (isa<sim::NetType>(root.getType()))
    return true;
  if (auto argument = dyn_cast<BlockArgument>(root);
      argument && argument.getOwner() == &function.getBody().front())
    if (auto kind = function.getArgAttrOfType<sim::CaptureKindAttr>(
            argument.getArgNumber(), sim::metadata::CaptureKind::getNameStr()))
      return kind.getValue() == sim::CaptureKind::Storage;
  return true;
}

Value UnitLowering::chooseStoredElement(Value exists, Value stored,
                                        Value missing, Location location) {
  Value choice =
      arith::SelectOp::create(builder, location, exists, stored, missing);
  storedElements.try_emplace(choice, stored);
  return choice;
}

/// A container that `value` holds where it was read from an existing element,
/// unless that element was given an empty one.
static Value getDefaultedContainer(OpBuilder &builder, Location location,
                                   Value value) {
  Type type = value.getType();
  bool inInitializer = false;
  while (sim::isAggregateType(type)) {
    unsigned ordinal = 0;
    if (auto record = dyn_cast<sim::UnpackedStructType>(type)) {
      ArrayAttr fields = record.getFields();
      auto found =
          inInitializer
              ? fields.end()
              : llvm::find_if(fields, [](Attribute attribute) {
                  auto field = cast<sim::FieldAttr>(attribute);
                  return field.getInitializer()
                             ? sim::containsSequentialContainer(field.getType())
                             : holdsContainerDefault(field.getType());
                });
      // An enclosing member initializer supplies all nested parts (IEEE
      // 1800-2023 7.2.2), so its inner struct fields may have no initializer of
      // their own.
      if (found == fields.end()) {
        inInitializer = true;
        found = llvm::find_if(fields, [](Attribute attribute) {
          return sim::containsSequentialContainer(
              cast<sim::FieldAttr>(attribute).getType());
        });
      }
      if (found == fields.end())
        return {};
      ordinal = found - fields.begin();
      inInitializer |= cast<sim::FieldAttr>(*found).getInitializer() != nullptr;
    }
    type = sim::getAggregateElementType(type, ordinal);
    value = sim::SimAggregateExtractOp::create(builder, location, type, value,
                                               ordinal);
  }
  return value;
}

Value UnitLowering::chooseStoredContainers(
    Value stored, std::function<Value()> denotesElement, bool testsContainer,
    Type type, ArrayRef<ReadSelect> selects, Location location) {
  ContainerChoice choice{{},
                         current,
                         {},
                         stored,
                         std::move(denotesElement),
                         testsContainer,
                         type,
                         SmallVector<ReadSelect>(selects)};
  Value container = testsContainer
                        ? getDefaultedContainer(builder, location, stored)
                        : Value{};
  Block *checkBlock = container ? addBlock() : nullptr;
  Block *missingBlock = addBlock();
  Block *mergeBlock = addBlock();
  mergeBlock->addArgument(stored.getType(), location);
  if (container) {
    Value isNull = sim::SimManagedIsNullOp::create(
        builder, location, builder.getI1Type(), container);
    cf::CondBranchOp::create(builder, location, isNull, checkBlock,
                             ValueRange{}, mergeBlock, ValueRange{stored});
    setCurrent(checkBlock);
  }
  Value exists = choice.denotesElement();
  // No index test means that the index is always in bounds.
  if (!exists)
    exists = arith::ConstantIntOp::create(builder, location, 1, 1);
  cf::CondBranchOp::create(builder, location, exists, mergeBlock,
                           ValueRange{stored}, missingBlock, ValueRange{});
  setCurrent(missingBlock);
  Value missing = createMissingPart(type, selects, location);
  if (!missing)
    return {};
  cf::BranchOp::create(builder, location, mergeBlock, ValueRange{missing});
  setCurrent(mergeBlock);
  Value merged = choice.merged = mergeBlock->getArgument(0);
  for (Block &block :
       llvm::make_range((checkBlock ? checkBlock : missingBlock)->getIterator(),
                        function.getBody().end()))
    choice.blocks.push_back(&block);
  storedElements.try_emplace(merged, stored);
  containerChoice = std::move(choice);
  return merged;
}

std::optional<UnitLowering::ContainerChoice>
UnitLowering::takeBackContainerChoice(Value merged) {
  if (!containerChoice || containerChoice->merged != merged ||
      !merged.use_empty())
    return std::nullopt;
  Block *merge = cast<BlockArgument>(merged).getOwner();
  if (current != merge || !merge->empty() ||
      containerChoice->blocks.back() != &function.getBody().back())
    return std::nullopt;
  ContainerChoice choice = std::move(*containerChoice);
  containerChoice.reset();
  storedElements.erase(merged);
  choice.origin->back().erase();
  for (Block *block : choice.blocks)
    block->dropAllReferences();
  for (Block *block : choice.blocks)
    block->erase();
  setCurrent(choice.origin);
  return choice;
}

arith::SelectOp UnitLowering::getStoredElementChoice(Value value) const {
  return storedElements.contains(value) ? value.getDefiningOp<arith::SelectOp>()
                                        : arith::SelectOp{};
}

Value UnitLowering::getStoredElement(Value value) const {
  while (Value stored = storedElements.lookup(value))
    value = stored;
  return value;
}

/// Whether IEEE 1800-2023 Table 7-1 gives the member `ordinal` of an array
/// element of `type` that does not exist another value than its storage read
/// does: a declared initial value or a null event.
static bool hasExplicitMemberDefault(Type type, unsigned ordinal) {
  auto record = dyn_cast<sim::UnpackedStructType>(type);
  if (!record)
    return analysis::hasExplicitDefault(type);
  auto field = cast<sim::FieldAttr>(record.getFields()[ordinal]);
  return field.getInitializer() ||
         analysis::hasExplicitDefault(field.getType());
}

/// Whether `missing` is the default of its type, with any string member
/// defaults stored, as createMissingElement makes it.
static bool isTypeDefault(Value missing) {
  if (auto strings = missing.getDefiningOp<sim::SimAggregateCreateStringsOp>())
    missing = strings.getInput();
  return missing.getDefiningOp<sim::SimAggregateDefaultOp>() != nullptr;
}

SmallVector<UnitLowering::ReadSelect>
UnitLowering::getReadSelects(Value reference) const {
  SmallVector<ReadSelect> selects;
  while (Operation *operation = reference.getDefiningOp()) {
    Type result = getReferenceElementType(reference);
    if (auto element = dyn_cast<sim::SimRefArrayElementOp>(operation)) {
      reference = element.getInput();
      selects.push_back({element.getIndex(), 0,
                         getReferenceElementType(reference), result, Value{}});
    } else if (auto member = dyn_cast<sim::SimRefSubelementOp>(operation)) {
      reference = member.getInput();
      SmallVector<ReadSelect> members;
      Type input = getReferenceElementType(reference);
      for (int64_t index : member.getIndices()) {
        Type selected =
            sim::getAggregateElementType(input, static_cast<unsigned>(index));
        members.push_back(
            {Value{}, static_cast<unsigned>(index), input, selected, Value{}});
        input = selected;
      }
      llvm::append_range(selects, llvm::reverse(members));
    } else if (auto path = dyn_cast<sim::SimArgumentRefFromPathOp>(operation)) {
      reference = path.getInput();
    } else if (auto element = dyn_cast<sim::SimReferencePathAggregateElementOp>(
                   operation)) {
      reference = element.getOwnerReference();
      selects.push_back({element.getIndex(), 0,
                         getReferenceElementType(reference), result, Value{}});
    } else if (auto indexed =
                   dyn_cast<sim::SimReferencePathIndexOp>(operation)) {
      selects.push_back({indexed.getIndex(), 0,
                         indexed.getContainer().getType(), result,
                         indexed.getContainer()});
      reference = indexed.getOwnerReference();
      if (!reference)
        break;
    } else if (auto slice =
                   dyn_cast<sim::SimReferencePathAggregateSliceOp>(operation)) {
      reference = slice.getOwnerReference();
      Type input = getReferenceElementType(reference);
      const auto *layout = loweringInputs.getAggregateMembers(input);
      if (!layout)
        break;
      auto ordinals = llvm::seq<unsigned>(0, layout->members.size());
      auto ordinal = llvm::find_if(ordinals, [&](unsigned candidate) {
        return layout->members[candidate].bitOffset == slice.getBitOffset() &&
               sim::getAggregateElementType(input, candidate) == result;
      });
      if (ordinal == ordinals.end())
        break;
      selects.push_back({Value{}, *ordinal, input, result, Value{}});
    } else {
      break;
    }
  }
  std::reverse(selects.begin(), selects.end());
  return selects;
}

Value UnitLowering::readElementOrDefault(Value reference, Value loaded,
                                         Location location) {
  SmallVector<ReadSelect> selects = getReadSelects(reference);
  // The element nearest to the variable that does not exist decides what is
  // read, so its choice comes last.
  for (size_t position = selects.size(); position-- != 0;) {
    const ReadSelect &element = selects[position];
    if (!element.index || !analysis::hasExplicitDefault(element.result))
      continue;
    ArrayRef<ReadSelect> inner = ArrayRef(selects).drop_front(position + 1);
    if (!inner.empty() &&
        !hasExplicitMemberDefault(element.result, inner.front().ordinal))
      continue;
    auto denotesStorage = [this, element, location]() -> Value {
      if (element.container) {
        Value size = sim::SimContainerSizeOp::create(
            builder, location, builder.getI64Type(), element.container);
        return arith::CmpIOp::create(builder, location,
                                     arith::CmpIPredicate::ult, element.index,
                                     size);
      }
      return arrayIndexDenotesStorage(element.index, element.input, location);
    };
    // Other parts of an element with containers need none of them.
    if (holdsContainerDefault(element.result) &&
        sim::containsSequentialContainer(loaded.getType())) {
      loaded = chooseStoredContainers(loaded, denotesStorage,
                                      /*testsContainer=*/true, element.result,
                                      inner, location);
      if (!loaded)
        return {};
      continue;
    }
    Value exists = denotesStorage();
    if (!exists)
      continue;
    Value missing = createMissingPart(element.result, inner, location);
    if (!missing)
      return {};
    loaded = chooseStoredElement(exists, loaded, missing, location);
  }
  return loaded;
}

Value UnitLowering::createMissingPart(Type type, ArrayRef<ReadSelect> selects,
                                      Location location) {
  sim::FrozenConstantAttr initializer;
  while (!selects.empty() &&
         !isa<sim::UnpackedUnionType>(selects.front().input)) {
    const ReadSelect &select = selects.front();
    if (initializer) {
      if (select.index)
        break;
      auto members = dyn_cast<ArrayAttr>(initializer.getValue());
      auto nested = (members && select.ordinal < members.size())
                        ? dyn_cast<sim::FrozenConstantAttr>(
                              members[select.ordinal])
                        : sim::FrozenConstantAttr{};
      if (!nested)
        break;
      initializer = nested;
    } else if (auto record = dyn_cast<sim::UnpackedStructType>(select.input)) {
      initializer = dyn_cast_or_null<sim::FrozenConstantAttr>(
          cast<sim::FieldAttr>(record.getFields()[select.ordinal])
              .getInitializer());
    }
    type = select.result;
    selects = selects.drop_front();
  }
  Value missing;
  if (initializer) {
    FailureOr<Value> value =
        sim::materializeFrozenConstant(builder, location, initializer);
    if (failed(value)) {
      emitError(location) << "cannot create default for a member";
      return {};
    }
    missing = *value;
  } else {
    missing = createMissingElement(builder, location, type);
  }
  for (const ReadSelect &select : selects) {
    if (!missing)
      break;
    missing = readMissingPart(missing, select, location);
  }
  return missing;
}

Value UnitLowering::readMissingPart(Value missing, const ReadSelect &select,
                                    Location location) {
  bool isUnion = isa<sim::UnpackedUnionType>(select.input);
  auto record = dyn_cast<sim::UnpackedStructType>(select.input);
  bool initialized =
      record &&
      cast<sim::FieldAttr>(record.getFields()[select.ordinal]).getInitializer();
  // Any other part of a default is the default of its own type. Make only
  // that, as the aggregate may be large, and with only its own strings.
  if (isTypeDefault(missing) && !isUnion && !initialized)
    return createMissingElement(builder, location, select.result);
  if (select.index)
    return select.container
               ? readContainerElement(missing, select.index, select.result,
                                      location)
               : readArrayElement(missing, select.index, select.result,
                                  location);
  if (isUnion)
    return sim::SimUnionExtractOp::create(builder, location, select.result,
                                          missing, select.ordinal);
  return sim::SimAggregateExtractOp::create(builder, location, select.result,
                                            missing, select.ordinal);
}

Value UnitLowering::readChosenMember(ContainerChoice &choice,
                                     const ReadSelect &select,
                                     Location location) {
  Value stored = sim::SimAggregateExtractOp::create(
      builder, location, select.result, choice.stored, select.ordinal);
  // An enclosing member's explicit initializer supplies every part beneath it
  // (IEEE 1800-2023 7.2.2, 7.4.5 Table 7-1, 7.8.6).
  bool suppliedByEnclosing =
      llvm::any_of(choice.selects, [](const ReadSelect &step) {
        auto record = dyn_cast<sim::UnpackedStructType>(step.input);
        return record &&
               cast<sim::FieldAttr>(record.getFields()[step.ordinal])
                   .getInitializer();
      });
  if (!suppliedByEnclosing &&
      !hasExplicitMemberDefault(select.input, select.ordinal))
    return stored;
  choice.selects.push_back(select);
  if (sim::containsSequentialContainer(select.result))
    return chooseStoredContainers(stored, std::move(choice.denotesElement),
                                  choice.testsContainer, choice.type,
                                  choice.selects, location);
  Value exists = choice.denotesElement();
  if (!exists)
    return stored;
  Value missing = createMissingPart(choice.type, choice.selects, location);
  return missing ? chooseStoredElement(exists, stored, missing, location)
                 : Value{};
}

Value UnitLowering::readMember(Value aggregate, unsigned ordinal,
                               Type memberType, Location location) {
  // Taking the choice back deletes `aggregate`.
  ReadSelect member{Value{}, ordinal, aggregate.getType(), memberType, Value{}};
  if (auto choice = takeBackContainerChoice(aggregate))
    return readChosenMember(*choice, member, location);
  arith::SelectOp choice = getStoredElementChoice(aggregate);
  if (!choice)
    return sim::SimAggregateExtractOp::create(builder, location, memberType,
                                              aggregate, ordinal);
  // Select the member first, so that it alone is read and chosen.
  Value stored =
      readMember(choice.getTrueValue(), ordinal, memberType, location);
  Value missing = choice.getFalseValue();
  if (isTypeDefault(missing) &&
      !hasExplicitMemberDefault(aggregate.getType(), ordinal))
    return stored;
  return chooseStoredElement(
      choice.getCondition(), stored,
      readMissingPart(
          missing,
          {Value{}, ordinal, aggregate.getType(), memberType, Value{}},
          location),
      location);
}

Value UnitLowering::readArrayElement(Value array, Value index, Type elementType,
                                     Location location) {
  if (arith::SelectOp choice = getStoredElementChoice(array)) {
    // As for a member, select the element first.
    Value stored =
        readArrayElement(choice.getTrueValue(), index, elementType, location);
    Value missing = choice.getFalseValue();
    if (isTypeDefault(missing) && !analysis::hasExplicitDefault(elementType))
      return stored;
    return chooseStoredElement(
        choice.getCondition(), stored,
        readMissingPart(
            missing, {index, 0, array.getType(), elementType, Value{}},
            location),
        location);
  }
  Value element = sim::SimArrayDynExtractOp::create(builder, location,
                                                    elementType, array, index);
  if (!analysis::hasExplicitDefault(elementType))
    return element;
  if (holdsContainerDefault(elementType))
    return chooseStoredContainers(
        element,
        [this, index, type = array.getType(), location]() {
          return arrayIndexDenotesStorage(index, type, location);
        },
        /*testsContainer=*/true, elementType, {}, location);
  Value exists = arrayIndexDenotesStorage(index, array.getType(), location);
  if (!exists)
    return element;
  return chooseStoredElement(
      exists, element, createMissingElement(builder, location, elementType),
      location);
}

Value UnitLowering::readContainerElement(Value container, Value index,
                                         Type elementType, Location location) {
  Value element = sim::SimContainerReadOp::create(
      builder, location, elementType, container, index);
  if (!analysis::hasExplicitDefault(elementType))
    return element;
  auto denotesElement = [this, container, index, location]() -> Value {
    Value size = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), container);
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                                 index, size);
  };
  if (holdsContainerDefault(elementType))
    return chooseStoredContainers(element, denotesElement,
                                  /*testsContainer=*/true, elementType, {},
                                  location);
  Value exists = denotesElement();
  return chooseStoredElement(
      exists, element, createMissingElement(builder, location, elementType),
      location);
}

FailureOr<Value> UnitLowering::loadReference(Value reference,
                                             Location location) {
  FailureOr<Value> loaded = loadStorage(reference, location);
  if (failed(loaded))
    return failure();
  return readElementOrDefault(reference, *loaded, location);
}

Value UnitLowering::randomObjectReference(Value owner,
                                          const RandomObjectSlot &slot,
                                          Type storageType, Location location) {
  auto ownerType = cast<sim::ClassHandleType>(owner.getType());
  Type fieldType = slot.element ? slot.element.getType() : storageType;
  return sim::SimClassFieldRefOp::create(
      builder, location,
      sim::ManagedRefType::get(function.getContext(), fieldType,
                               ownerType.getClassName()),
      owner, slot.field);
}

FailureOr<Value> UnitLowering::loadRandomObject(Value reference,
                                                const RandomObjectSlot &slot,
                                                Location location) {
  FailureOr<Value> loaded = loadReference(reference, location);
  if (failed(loaded) || !slot.element)
    return loaded;
  Value object = *loaded;
  for (int64_t ordinal : slot.element.getOrdinals().asArrayRef())
    object = sim::SimAggregateExtractOp::create(
        builder, location,
        sim::getAggregateElementType(object.getType(), ordinal), object,
        builder.getI64IntegerAttr(ordinal));
  return object;
}

FailureOr<Value> UnitLowering::loadRandomObject(Value owner,
                                                const RandomObjectSlot &slot,
                                                Type storageType,
                                                Location location) {
  return loadRandomObject(
      randomObjectReference(owner, slot, storageType, location), slot,
      location);
}

FailureOr<Value> UnitLowering::loadStorage(Value reference, Location location) {
  if (auto type = dyn_cast<sim::RefType>(reference.getType())) {
    if (sampleAssertionValues && isSampledReference(reference) &&
        sim::getSampledValueWidth(type.getElementType())) {
      // Clocked samplers record whole variables. canLowerClockedHistory
      // admits only operands that read one before any selection.
      if (clockedHistoryRead)
        return emitError(location)
                   << "past sampled value requires whole packed variables",
               failure();
      return emitPreponedSampleRead(builder, location,
                                    function.getBody().front().getArgument(0),
                                    reference, type.getElementType());
    }
    return sim::SimRefLoadOp::create(builder, location, type.getElementType(),
                                     reference)
        .getResult();
  }
  if (auto type = dyn_cast<sim::NetType>(reference.getType())) {
    if (sampleAssertionValues && isSampledReference(reference))
      return emitPreponedSampleRead(builder, location,
                                    function.getBody().front().getArgument(0),
                                    reference, type.getElementType());
    return sim::SimNetReadOp::create(builder, location, type.getElementType(),
                                     reference)
        .getResult();
  }
  if (auto type = dyn_cast<sim::ManagedRefType>(reference.getType())) {
    recordManagedRead(reference, location);
    return sim::SimManagedLoadOp::create(builder, location,
                                         type.getElementType(), reference)
        .getResult();
  }
  if (auto type = dyn_cast<sim::ArgumentRefType>(reference.getType()))
    return sim::SimArgumentRefLoadOp::create(builder, location,
                                             type.getElementType(), reference)
        .getResult();
  if (auto type = dyn_cast<sim::ReferencePathType>(reference.getType())) {
    Type argumentType =
        sim::ArgumentRefType::get(function.getContext(), type.getElementType());
    Value argument = sim::SimArgumentRefFromPathOp::create(
        builder, location, argumentType, reference);
    return sim::SimArgumentRefLoadOp::create(builder, location,
                                             type.getElementType(), argument)
        .getResult();
  }
  return failure();
}

/// The associative array entry that `reference` names or selects a member of.
static sim::SimReferencePathAssocOp getReferencedEntry(Value reference) {
  while (Operation *definition = reference.getDefiningOp()) {
    if (auto entry = dyn_cast<sim::SimReferencePathAssocOp>(definition))
      return entry;
    if (auto element =
            dyn_cast<sim::SimReferencePathAggregateElementOp>(definition))
      reference = element.getOwnerReference();
    else if (auto slice =
                 dyn_cast<sim::SimReferencePathAggregateSliceOp>(definition))
      reference = slice.getOwnerReference();
    else if (auto view = dyn_cast<sim::SimArgumentRefFromPathOp>(definition))
      reference = view.getInput();
    else if (auto view = dyn_cast<sim::SimArgumentRefRetypeOp>(definition))
      reference = view.getInput();
    else
      break;
  }
  return {};
}

FailureOr<Value> UnitLowering::bindReferenceArgument(Value actual,
                                                     Type formalType,
                                                     Location location,
                                                     bool reportingCall) {
  if (failed(recordReferenceRead(actual, location, reportingCall)))
    return failure();
  llvm::SaveAndRestore recorded(sensitivityExcluded, true);
  Value invalidAssocKey;
  if (failed(allocateReferencedEntry(actual, location, /*allocated=*/nullptr,
                                     &invalidAssocKey)))
    return failure();

  // IEEE 1800-2023 7.2.2, 7.4.5 Table 7-1, 7.8.6, 13.5.2: an out-of-bounds
  // element of an unpacked array (or a member selected from it) passed by
  // reference reads as its explicit default rather than zero/empty. Only
  // indexed levels that carry an explicit default are checked; in-bounds
  // references pass directly with no allocation.
  SmallVector<ReadSelect> selects = getReadSelects(actual);
  sim::SimReferencePathAssocOp assocEntry =
      invalidAssocKey ? getReferencedEntry(actual)
                      : sim::SimReferencePathAssocOp{};
  Type assocEntryType =
      assocEntry ? getReferenceElementType(assocEntry.getResult()) : Type{};
  bool checkInvalidAssocDefault =
      assocEntry && holdsContainerDefault(assocEntryType) &&
      (selects.empty() ||
       hasExplicitMemberDefault(assocEntryType, selects.front().ordinal));

  SmallVector<size_t, 4> defaultedLevels;
  for (size_t position = 0; position != selects.size(); ++position) {
    const ReadSelect &element = selects[position];
    if (!element.index || !analysis::hasExplicitDefault(element.result))
      continue;
    ArrayRef<ReadSelect> inner = ArrayRef(selects).drop_front(position + 1);
    if (!inner.empty() &&
        !hasExplicitMemberDefault(element.result, inner.front().ordinal))
      continue;
    defaultedLevels.push_back(position);
  }
  if (!checkInvalidAssocDefault && defaultedLevels.empty())
    return toArgumentReference(actual, formalType, location);

  Type actualElementType = getReferenceElementType(actual);
  if (!sim::haveCompatibleArgumentRefLayout(actualElementType, formalType))
    return failure();
  FailureOr<ContainerElementDescriptor> descriptor =
      describeContainerElement(actualElementType, location);
  if (failed(descriptor))
    return toArgumentReference(actual, formalType, location);

  Type resultType =
      sim::ArgumentRefType::get(function.getContext(), formalType);
  Block *mergeBlock = addBlock();
  mergeBlock->addArgument(resultType, location);

  auto emitMissingReference = [&](Type missingBaseType,
                                  ArrayRef<ReadSelect> inner) -> LogicalResult {
    Value missing = createMissingPart(missingBaseType, inner, location);
    if (!missing)
      return failure();
    Value zero = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
    Type queueType = sim::QueueType::get(function.getContext(),
                                         actualElementType, /*bound=*/0);
    Value box = sim::SimContainerCreateOp::create(
        builder, location, queueType, zero, descriptor->typeID,
        descriptor->kind, descriptor->flags, descriptor->valueSize,
        descriptor->alignment, descriptor->bitWidth, descriptor->traceOffsets,
        descriptor->traceKinds, sim::ContainerKind::Queue, UINT64_MAX);
    sim::SimContainerWriteOp::create(builder, location, box, zero, missing);
    Value path = sim::SimReferencePathIndexOp::create(
        builder, location,
        sim::ReferencePathType::get(function.getContext(), actualElementType),
        function.getBody().front().getArgument(0), box, zero,
        /*owner_reference=*/Value{});
    FailureOr<Value> fallback = toArgumentReference(path, formalType, location);
    if (failed(fallback))
      return failure();
    cf::BranchOp::create(builder, location, mergeBlock, ValueRange{*fallback});
    return success();
  };

  if (checkInvalidAssocDefault) {
    Value hasDefault = sim::SimAssocHasDefaultOp::create(
        builder, location, builder.getI1Type(), assocEntry.getArray());
    Value trueConst = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    Value noUserDefault =
        arith::XOrIOp::create(builder, location, hasDefault, trueConst);
    Value useTypeDefault = arith::AndIOp::create(
        builder, location, invalidAssocKey, noUserDefault);
    Block *missingBlock = addBlock();
    Block *nextBlock = addBlock();
    cf::CondBranchOp::create(builder, location, useTypeDefault, missingBlock,
                             ValueRange{}, nextBlock, ValueRange{});
    setCurrent(missingBlock);
    if (failed(emitMissingReference(assocEntryType, selects)))
      return failure();
    setCurrent(nextBlock);
  }

  // Check outermost to innermost: the outermost nonexistent element decides
  // the Table 7-1 default value.
  for (size_t position : defaultedLevels) {
    const ReadSelect &element = selects[position];
    Value exists;
    if (element.container) {
      Value size = sim::SimContainerSizeOp::create(
          builder, location, builder.getI64Type(), element.container);
      exists = arith::CmpIOp::create(builder, location,
                                     arith::CmpIPredicate::ult, element.index,
                                     size);
    } else {
      exists = arrayIndexDenotesStorage(element.index, element.input, location);
    }
    if (!exists)
      continue;
    Block *nextBlock = addBlock();
    Block *missingBlock = addBlock();
    cf::CondBranchOp::create(builder, location, exists, nextBlock, ValueRange{},
                             missingBlock, ValueRange{});
    setCurrent(missingBlock);
    ArrayRef<ReadSelect> inner = ArrayRef(selects).drop_front(position + 1);
    if (failed(emitMissingReference(element.result, inner)))
      return failure();
    setCurrent(nextBlock);
  }

  FailureOr<Value> live = toArgumentReference(actual, formalType, location);
  if (failed(live))
    return failure();
  cf::BranchOp::create(builder, location, mergeBlock, ValueRange{*live});
  setCurrent(mergeBlock);
  return mergeBlock->getArgument(0);
}

FailureOr<Value> UnitLowering::loadOwningContainer(Value reference,
                                                   Location location,
                                                   Value *invalidKey) {
  if (invalidKey)
    *invalidKey = {};
  sim::SimReferencePathAssocOp entry = getReferencedEntry(reference);
  if (!entry)
    return loadReference(reference, location);
  Type entryType = getReferenceElementType(entry.getResult());
  Type containerType = getReferenceElementType(reference);
  // Look up the entry once: `entry_only` reports whether an actual entry
  // exists (not merely a user default), so hits pay no second lookup or
  // reload, while misses allocate and reload so the entry owns its own copy
  // of any default (IEEE 1800-2023 7.8.7, 7.9.11, 13.5.2).
  auto read = sim::SimAssocTryReadOp::create(
      builder, location, entryType, builder.getI1Type(), entry.getArray(),
      entry.getKey(), /*quiet=*/true, /*entry_only=*/true);
  auto projectFromEntry = [&](Value entryValue) -> Value {
    SmallVector<Operation *> steps;
    for (Value current = reference; current != entry.getResult();) {
      Operation *definition = current.getDefiningOp();
      if (!definition)
        return {};
      if (auto view = dyn_cast<sim::SimArgumentRefFromPathOp>(definition)) {
        current = view.getInput();
        continue;
      }
      if (auto view = dyn_cast<sim::SimArgumentRefRetypeOp>(definition)) {
        current = view.getInput();
        continue;
      }
      if (auto element =
              dyn_cast<sim::SimReferencePathAggregateElementOp>(definition)) {
        steps.push_back(definition);
        current = element.getOwnerReference();
        continue;
      }
      if (auto slice =
              dyn_cast<sim::SimReferencePathAggregateSliceOp>(definition)) {
        steps.push_back(definition);
        current = slice.getOwnerReference();
        continue;
      }
      return {};
    }
    Value value = entryValue;
    for (Operation *step : llvm::reverse(steps)) {
      Type result = getReferenceElementType(step->getResult(0));
      if (auto element =
              dyn_cast<sim::SimReferencePathAggregateElementOp>(step)) {
        value = sim::SimArrayDynExtractOp::create(builder, location, result,
                                                  value, element.getIndex());
        continue;
      }
      auto slice = cast<sim::SimReferencePathAggregateSliceOp>(step);
      Type input = value.getType();
      const auto *layout = loweringInputs.getAggregateMembers(input);
      if (!layout)
        return {};
      auto ordinals = llvm::seq<unsigned>(0, layout->members.size());
      auto ordinal = llvm::find_if(ordinals, [&](unsigned candidate) {
        return layout->members[candidate].bitOffset == slice.getBitOffset() &&
               sim::getAggregateElementType(input, candidate) == result;
      });
      if (ordinal == ordinals.end())
        return {};
      if (isa<sim::UnpackedUnionType>(input))
        value = sim::SimUnionExtractOp::create(builder, location, result, value,
                                               *ordinal);
      else
        value = sim::SimAggregateExtractOp::create(builder, location, result,
                                                   value, *ordinal);
    }
    return value.getType() == containerType ? value : Value{};
  };
  bool hasFourStateKey = isa_and_nonnull<sim::LogicType>(
      sim::getPackedScalarType(entry.getKey().getType()));
  bool trackInvalidKey = hasFourStateKey && invalidKey != nullptr;
  Value falseConst =
      trackInvalidKey
          ? Value(arith::ConstantOp::create(builder, location,
                                            builder.getI1Type(),
                                            builder.getBoolAttr(false)))
          : Value{};
  Value trueConst =
      trackInvalidKey
          ? Value(arith::ConstantOp::create(builder, location,
                                            builder.getI1Type(),
                                            builder.getBoolAttr(true)))
          : Value{};
  auto resumeArgs = [&](Value value, Value invalid) {
    SmallVector<Value, 2> args{value};
    if (trackInvalidKey)
      args.push_back(invalid);
    return args;
  };
  Value rawProjected = projectFromEntry(read.getValue());
  bool needsIndexedDefault = llvm::any_of(
      getReadSelects(reference), [](const ReadSelect &select) {
        return select.index && analysis::hasExplicitDefault(select.result);
      });
  Value projected = needsIndexedDefault ? Value{} : rawProjected;
  Block *hit = projected ? nullptr : addBlock();
  Block *missing = addBlock();
  Block *resume = addBlock();
  resume->addArgument(containerType, location);
  if (trackInvalidKey)
    resume->addArgument(builder.getI1Type(), location);
  if (projected)
    cf::CondBranchOp::create(builder, location, read.getPresent(), resume,
                             resumeArgs(projected, falseConst), missing,
                             ValueRange{});
  else
    cf::CondBranchOp::create(builder, location, read.getPresent(), hit,
                             ValueRange{}, missing, ValueRange{});
  if (hit) {
    setCurrent(hit);
    Value value;
    if (rawProjected) {
      value = readElementOrDefault(reference, rawProjected, location);
      if (!value)
        return failure();
    } else {
      FailureOr<Value> loaded = loadReference(reference, location);
      if (failed(loaded))
        return failure();
      value = *loaded;
    }
    cf::BranchOp::create(builder, location, resume,
                         resumeArgs(value, falseConst));
  }
  setCurrent(missing);
  // A key with x or z bits names no entry (7.8.6). Isolate any container
  // supplied by a user default so references through an invalid key cannot
  // mutate the associative array's default value in place (7.9.11).
  if (hasFourStateKey) {
    FailureOr<Value> key = toPackedScalar(entry.getKey(), location);
    if (failed(key))
      return failure();
    Value known = splitKnownBits(*key, location).second;
    Block *allocate = addBlock();
    Block *unknownKey = addBlock();
    cf::CondBranchOp::create(builder, location, known, allocate, ValueRange{},
                             unknownKey, ValueRange{});
    setCurrent(unknownKey);
    Value fallback = rawProjected;
    if (holdsContainerDefault(entryType)) {
      llvm::SaveAndRestore recorded(sensitivityExcluded, true);
      FailureOr<Value> entryDefault =
          loadAssocEntry(entry.getArray(), entry.getKey(), entryType, location,
                         /*knownMissing=*/true);
      if (failed(entryDefault))
        return failure();
      fallback = projectFromEntry(*entryDefault);
    }
    if (fallback && needsIndexedDefault) {
      fallback = readElementOrDefault(reference, fallback, location);
      if (!fallback)
        return failure();
    }
    if (!fallback) {
      FailureOr<Value> loaded = loadReference(reference, location);
      if (failed(loaded))
        return failure();
      fallback = *loaded;
    }
    Value isolated = cloneSequentialValue(fallback, location);
    cf::BranchOp::create(builder, location, resume,
                         resumeArgs(isolated, trueConst));
    setCurrent(allocate);
  }
  llvm::SaveAndRestore recorded(sensitivityExcluded, true);
  FailureOr<Value> value =
      loadAssocEntry(entry.getArray(), entry.getKey(), entryType, location,
                     /*knownMissing=*/true);
  // Passing the entry is no write by the process (9.2.2.2.1).
  llvm::SaveAndRestore<decltype(observedWrites)> unobserved(observedWrites,
                                                            nullptr);
  if (failed(value) ||
      failed(storeReference(entry.getResult(), *value, location)))
    return failure();
  sim::mark<sim::metadata::MakesReferencedElement>(&current->back());
  FailureOr<Value> allocated = loadReference(reference, location);
  if (failed(allocated))
    return failure();
  cf::BranchOp::create(builder, location, resume,
                       resumeArgs(*allocated, falseConst));
  setCurrent(resume);
  Value container = resume->getArgument(0);
  if (trackInvalidKey)
    *invalidKey = resume->getArgument(1);
  if (projected)
    recordContainerSource(container, projected);
  return container;
}

LogicalResult UnitLowering::allocateReferencedEntry(Value actual,
                                                    Location location,
                                                    bool *allocated,
                                                    Value *invalidKey) {
  if (allocated)
    *allocated = false;
  if (invalidKey)
    *invalidKey = {};
  sim::SimReferencePathAssocOp entry = getReferencedEntry(actual);
  if (!entry)
    return success();
  if (allocated)
    *allocated = true;
  Block *resume = addBlock();
  // A key with x or z bits names no entry (7.8.6).
  if (isa_and_nonnull<sim::LogicType>(
          sim::getPackedScalarType(entry.getKey().getType()))) {
    FailureOr<Value> key = toPackedScalar(entry.getKey(), location);
    if (failed(key))
      return failure();
    Value known = splitKnownBits(*key, location).second;
    if (invalidKey) {
      Value trueConst = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(true));
      *invalidKey =
          arith::XOrIOp::create(builder, location, known, trueConst);
    }
    Block *valid = addBlock();
    cf::CondBranchOp::create(builder, location, known, valid, ValueRange{},
                             resume, ValueRange{});
    setCurrent(valid);
  }
  Value exists = sim::SimAssocExistsOp::create(
      builder, location, builder.getI1Type(), entry.getArray(), entry.getKey());
  Block *allocate = addBlock();
  cf::CondBranchOp::create(builder, location, exists, resume, ValueRange{},
                           allocate, ValueRange{});
  setCurrent(allocate);
  FailureOr<Value> value = loadAssocEntry(
      entry.getArray(), entry.getKey(),
      getReferenceElementType(entry.getResult()), location,
      /*knownMissing=*/true);
  // Passing the entry is no write by the process (9.2.2.2.1).
  llvm::SaveAndRestore<decltype(observedWrites)> unobserved(observedWrites,
                                                            nullptr);
  if (failed(value) ||
      failed(storeReference(entry.getResult(), *value, location)))
    return failure();
  sim::mark<sim::metadata::MakesReferencedElement>(&current->back());
  cf::BranchOp::create(builder, location, resume);
  setCurrent(resume);
  return success();
}

/// The most views always_comb watches in one unpacked variable it also writes.
/// Above it the process watches the whole variable and ignores the changes it
/// makes itself, which only works for blocking assignments: the update of a
/// nonblocking one comes when the process already waits.
static constexpr unsigned maxSensitivityViews = 64;
static constexpr unsigned maxNonblockingSensitivityViews = 4096;

LogicalResult UnitLowering::publishContainer(Value reference, Value container,
                                             Location location) {
  // Storing an empty container where the variable holds none leaves its value
  // as it was, so it is no write of the variable to the process
  // (IEEE 1800-2023 9.2.2.2.1).
  llvm::SaveAndRestore<decltype(observedWrites)> unobserved(observedWrites,
                                                            nullptr);
  if (failed(storeReference(reference, container, location)))
    return failure();
  sim::mark<sim::metadata::MakesReferencedElement>(&current->back());
  return success();
}

LogicalResult UnitLowering::storeReference(Value reference, Value value,
                                           Location location,
                                           StoredValue stored) {
  // Function output/inout copy-back uses this path without a CapturedLValue.
  // It is still a write for implicit sensitivity (IEEE 1800-2023 9.2.2.2.1),
  // including when the actual is an indexed view of a captured declaration.
  recordImplicitWrite(reference);
  if (stored == StoredValue::Borrowed)
    value = cloneSequentialValue(value, location);
  if (isa<sim::RefType>(reference.getType())) {
    if (std::optional<uint64_t> siteID =
            getProceduralTimingPathStorageID(reference))
      sim::SimRefStoreProceduralPathOp::create(
          builder, location, reference, value, Value{},
          builder.getI64IntegerAttr(*siteID), builder.getBoolAttr(false));
    else
      sim::SimRefStoreOp::create(builder, location, value, reference);
  } else if (isa<sim::ManagedRefType>(reference.getType()))
    sim::SimManagedStoreOp::create(builder, location, value, reference);
  else if (isa<sim::ArgumentRefType>(reference.getType()))
    sim::SimArgumentRefStoreOp::create(builder, location, value, reference);
  else if (auto type = dyn_cast<sim::ReferencePathType>(reference.getType())) {
    Type argumentType =
        sim::ArgumentRefType::get(function.getContext(), type.getElementType());
    Value argument = sim::SimArgumentRefFromPathOp::create(
        builder, location, argumentType, reference);
    sim::SimArgumentRefStoreOp::create(builder, location, value, argument);
  } else
    return failure();
  return success();
}

FailureOr<Value> UnitLowering::toArgumentReference(Value reference,
                                                   Type elementType,
                                                   Location location) {
  Type referenceElementType = getReferenceElementType(reference);
  if (!sim::haveCompatibleArgumentRefLayout(referenceElementType, elementType))
    return failure();
  Type resultType =
      sim::ArgumentRefType::get(function.getContext(), elementType);
  if (isa<sim::ArgumentRefType>(reference.getType())) {
    if (referenceElementType == elementType)
      return reference;
    return sim::SimArgumentRefRetypeOp::create(builder, location, resultType,
                                               reference)
        .getResult();
  }
  if (isa<sim::RefType>(reference.getType())) {
    recordSensitivity(reference);
    return sim::SimArgumentRefFromRefOp::create(builder, location, resultType,
                                                reference)
        .getResult();
  }
  if (isa<sim::ManagedRefType>(reference.getType()))
    return sim::SimArgumentRefFromManagedOp::create(builder, location,
                                                    resultType, reference)
        .getResult();
  if (isa<sim::ReferencePathType>(reference.getType()))
    return sim::SimArgumentRefFromPathOp::create(builder, location, resultType,
                                                 reference)
        .getResult();
  return failure();
}

std::optional<uint64_t>
UnitLowering::getProceduralTimingPathStorageID(Value reference) const {
  auto refType =
      reference ? dyn_cast<sim::RefType>(reference.getType()) : sim::RefType{};
  if (!refType)
    return std::nullopt;
  std::optional<unsigned> width = sim::getPackedWidth(refType.getElementType());
  if (!width || *width == 0)
    return std::nullopt;
  if (!snapshot.hasVariablePaths())
    return std::nullopt;
  sim::SimFuncOp func = function;
  if (sim::has<sim::metadata::StaticInitializer>(func) ||
      snapshot.rootInitializerCallees.contains(func.getSymNameAttr()))
    return std::nullopt;
  Value root = reference;
  while (true) {
    if (auto extract = root.getDefiningOp<sim::SimRefExtractOp>()) {
      root = extract.getInput();
      continue;
    }
    if (auto extract = root.getDefiningOp<sim::SimRefDynExtractOp>()) {
      root = extract.getInput();
      continue;
    }
    if (auto subelement = root.getDefiningOp<sim::SimRefSubelementOp>()) {
      root = subelement.getInput();
      continue;
    }
    if (auto elem = root.getDefiningOp<sim::SimRefArrayElementOp>()) {
      root = elem.getInput();
      continue;
    }
    break;
  }
  // Block arguments and interface selections can carry several actuals.
  // Route an uncertain root through the same run-time destination lookup.
  uint64_t id;
  if (auto storage = root.getDefiningOp<sim::SimContextStorageOp>()) {
    id = storage.getId();
  } else if (auto argument = dyn_cast<BlockArgument>(root)) {
    if (argument.getOwner() != &func.getBody().front())
      return 0;
    auto descriptor = func.getArgAttrOfType<IntegerAttr>(
        argument.getArgNumber(), sim::metadata::DescriptorId::getNameStr());
    if (!descriptor)
      return 0;
    id = descriptor.getValue().getZExtValue();
  } else if (root.getDefiningOp<sim::SimRefAllocOp>()) {
    return std::nullopt;
  } else {
    return 0;
  }
  if (!snapshot.unknownPathDestination &&
      !snapshot.proceduralTimingPathStorages.contains(id))
    return std::nullopt;
  return id;
}

void UnitLowering::emitBranch(Block *destination) {
  if (current->empty() || !current->back().hasTrait<OpTrait::IsTerminator>())
    cf::BranchOp::create(builder, function.getLoc(), destination);
}

void UnitLowering::moveToRegion(Value ended, sim::EventRegionAttr region,
                                Location location) {
  Block *moved = addBlock();
  auto wait = sim::SimSuspendAwaitOp::create(
      builder, location, ended, ValueRange{}, schedule::ContinuationSiteAttr{},
      region, moved);
  nonFlushingSuspensions.insert(wait);
  setCurrent(moved);
}

void UnitLowering::emitControlLeaves(size_t first, Location location) {
  for (const ControlScope &scope :
       llvm::reverse(ArrayRef(controlScopes).drop_front(first))) {
    if (scope.coverageBlockEventTargetID)
      emitCovergroupBlockEvent(*scope.coverageBlockEventTargetID,
                               /*eventKind=*/1, location);
    sim::SimControlLeaveOp::create(builder, location, scope.activation);
  }
}

void UnitLowering::emitCovergroupBlockEvent(uint64_t targetID,
                                            uint32_t eventKind,
                                            Location location) {
  sim::SimCovergroupBlockEventFireOp::create(
      builder, location, function.getBody().front().getArgument(0), thisObject,
      builder.getI64IntegerAttr(targetID),
      sim::BlockEventKindAttr::get(
          builder.getContext(), static_cast<sim::BlockEventKind>(eventKind)));
}

InFlightDiagnostic UnitLowering::unsupported(Operation *op) {
  return emitError(getSemanticLocation(op))
         << "unsupported semantic node in the first simulation slice: "
         << op->getName();
}

void UnitLowering::recordSensitivity(Value value) {
  if (sensitivityExcluded)
    return;
  if (!isa<sim::EventType, sim::ManagedWatchType, sim::ArgumentRefType,
           sim::RefType, sim::NetType>(value.getType()))
    return;
  if (infersProceduralSensitivity() &&
      (isa<sim::EventType>(value.getType()) ||
       isa_and_nonnull<sim::ChandleType>(getReferenceElementType(value))))
    return;
  // `@*` waits for the variable, also where the statement selects from it (IEEE
  // 1800-2023 9.4.2.2). The wait can't name what the statement selects.
  if (observesImplicitEvent() &&
      isa<sim::RefType, sim::NetType>(value.getType()) &&
      value.getParentBlock() != &function.getBody().front()) {
    if (isa<sim::RefType>(value.getType()))
      value = getReferenceWindow(value).root;
    else
      while (auto ext = value.getDefiningOp<sim::SimNetExtractOp>())
        value = ext.getInput();
    // A virtual member itself is not an inferred input (25.9).
    if (auto arg = dyn_cast<BlockArgument>(value);
        arg && arg.getOwner() != &function.getBody().front())
      return;
  }
  // In a process, only managed inputs need a separate pass at the wait.
  if (observedDependencies &&
      (observedDependencies != implicitProcessDependencySet ||
       isa<sim::ManagedWatchType>(value.getType())))
    observedDependencies->insert(value);
  if (observesImplicitEvent() && implicitEventReads &&
      !selectionRecordsReadWindow)
    (*implicitEventReads)[value].push_back({0, UINT64_MAX});
  if (observesImplicitEvent() ||
      !isa<sim::RefType, sim::NetType>(value.getType()))
    return;
  if (auto argument = dyn_cast<BlockArgument>(value);
      argument && argument.getOwner() == &function.getBody().front()) {
    sensitivity.insert(value);
    if (!selectionRecordsReadWindow)
      sensitivityReadWindows[value].push_back({0, UINT64_MAX});
  }
}

void UnitLowering::markInsensitive(Operation *operation) const {
  if (sensitivityExcluded || inAssertionAction)
    sim::mark<sim::metadata::NoImplicitSensitivity>(operation);
}

void UnitLowering::recordReadWindows(Value reference,
                                     DenseI64ArrayAttr windows) {
  if (sensitivityExcluded)
    return;
  SensitivityReads &reads = sensitivityReadWindows[reference];
  if (!windows) {
    reads.push_back({0, UINT64_MAX});
    return;
  }
  ArrayRef<int64_t> parts = windows;
  for (size_t part = 0; part < parts.size(); part += 2)
    reads.push_back(SensitivityRead::decode(parts[part], parts[part + 1]));
}

void UnitLowering::recordNetViewSensitivity(Value view, Value net) {
  if (sensitivityExcluded)
    return;
  if (observesImplicitEvent()) {
    recordSensitivity(net);
    return;
  }
  // An event-control dependency set keeps watching the whole capture.
  if (observedDependencies)
    observedDependencies->insert(net);
  // IEEE 1800-2023 9.2.2.2.1: implicit sensitivity watches the longest static
  // prefix of a select, so a combinational process watches only the selected
  // element of a built-in net capture.
  if (auto argument = dyn_cast<BlockArgument>(net);
      argument && argument.getOwner() == &function.getBody().front())
    sensitivity.insert(view);
}

bool UnitLowering::calleeBodyReadsAreSensitive(bool task) {
  // IEEE 1800-2023 9.4.2.2: @* adds what its statement reads, including call
  // arguments, but nothing a called subroutine reads (9.2.2.2.2).
  if (sensitivityExcluded ||
      (observedDependencies &&
       observedDependencies == implicitEventDependencies))
    return false;
  switch (function.getEntryKind()) {
  case sim::EntryKind::Continuous:
  case sim::EntryKind::PortInput:
  case sim::EntryKind::PortOutput:
    return false;
  // 9.2.2.2.1: always_comb, and by 9.2.2.3 always_latch, is sensitive to what
  // a called function reads, but the contents of a task add nothing.
  case sim::EntryKind::AlwaysComb:
  case sim::EntryKind::AlwaysLatch:
    return !task;
  default:
    return true;
  }
}

bool UnitLowering::methodBodyReadsAreSensitive() {
  // IEEE 1800-2023 9.2.2.2.1: a method call of an object adds nothing to the
  // sensitivity of always_comb and always_latch but what its arguments read.
  return function.getEntryKind() != sim::EntryKind::AlwaysComb &&
         function.getEntryKind() != sim::EntryKind::AlwaysLatch &&
         calleeBodyReadsAreSensitive(/*task=*/false);
}

FailureOr<Value> UnitLowering::rematerializeManagedInput(Value value) {
  if (!sharesSelections || !value.getDefiningOp<sim::SimManagedLoadOp>())
    return makeManagedInput(value);
  if (auto made = selectedValues.find(value); made != selectedValues.end())
    return made->second;
  FailureOr<Value> made = makeManagedInput(value);
  if (succeeded(made))
    selectedValues.try_emplace(value, *made);
  return made;
}

FailureOr<Value> UnitLowering::makeManagedInput(Value value) {
  if (Value capture = branchInputs.lookup(value))
    return rematerializeManagedInput(capture);
  value = getStoredElement(value);
  if (selectsElementsAgain)
    if (Value container = materializedContainerSources.lookup(value))
      value = container;
  if (auto extract = value.getDefiningOp<sim::SimAggregateExtractOp>()) {
    FailureOr<Value> input = rematerializeManagedInput(extract.getInput());
    if (failed(input))
      return failure();
    return sim::SimAggregateExtractOp::create(builder, extract.getLoc(),
                                              extract.getResult().getType(),
                                              *input, extract.getIndexAttr())
        .getResult();
  }
  if (auto extract = value.getDefiningOp<sim::SimUnionExtractOp>()) {
    FailureOr<Value> input = rematerializeManagedInput(extract.getInput());
    if (failed(input))
      return failure();
    return sim::SimUnionExtractOp::create(builder, extract.getLoc(),
                                          extract.getResult().getType(), *input,
                                          extract.getIndexAttr())
        .getResult();
  }
  if (auto extract = value.getDefiningOp<sim::SimRefSubelementOp>()) {
    FailureOr<Value> input = rematerializeManagedInput(extract.getInput());
    if (failed(input))
      return failure();
    return sim::SimRefSubelementOp::create(builder, extract.getLoc(),
                                           extract.getResult().getType(),
                                           *input, extract.getIndicesAttr())
        .getResult();
  }
  if (auto field = value.getDefiningOp<sim::SimClassFieldRefOp>()) {
    FailureOr<Value> object = rematerializeManagedInput(field.getObject());
    if (failed(object))
      return failure();
    return sim::SimClassFieldRefOp::create(builder, field.getLoc(),
                                           field.getResult().getType(), *object,
                                           field.getFieldAttr())
        .getResult();
  }
  if (auto load = value.getDefiningOp<sim::SimManagedLoadOp>()) {
    FailureOr<Value> reference = rematerializeManagedInput(load.getReference());
    if (failed(reference))
      return failure();
    // A syntactic read may have occurred only on one short-circuit path.
    // Rebuilding it at the common wait point must not turn a skipped null
    // property dereference into a runtime error. The default value takes its
    // place: a null managed result, event or process contributes token zero
    // and remains dormant until the enclosing field or declaration dependency
    // changes.
    Type loaded = load.getResult().getType();
    if (auto field = (*reference).getDefiningOp<sim::SimClassFieldRefOp>()) {
      Value null =
          isa<sim::EventType>(loaded)
              ? sim::SimEventNullOp::create(builder, load.getLoc(), loaded)
                    .getResult()
              : createDefaultValue(builder, load.getLoc(), loaded);
      if (!null)
        return failure();
      Value isNull = sim::SimManagedIsNullOp::create(
          builder, load.getLoc(), builder.getI1Type(), field.getObject());
      Block *present = addBlock();
      Block *ready = addBlock();
      ready->addArgument(loaded, load.getLoc());
      cf::CondBranchOp::create(builder, load.getLoc(), isNull, ready,
                               ValueRange{null}, present, ValueRange{});
      setCurrent(present);
      Value value = sim::SimManagedLoadOp::create(builder, load.getLoc(),
                                                  loaded, *reference);
      cf::BranchOp::create(builder, load.getLoc(), ready, ValueRange{value});
      setCurrent(ready);
      return ready->getArgument(0);
    }
    return sim::SimManagedLoadOp::create(builder, load.getLoc(),
                                         load.getResult().getType(), *reference)
        .getResult();
  }
  if (auto load = value.getDefiningOp<sim::SimRefLoadOp>()) {
    FailureOr<Value> input = rematerializeManagedInput(load.getReference());
    if (failed(input))
      return failure();
    return sim::SimRefLoadOp::create(builder, load.getLoc(), load.getType(),
                                     *input)
        .getResult();
  }
  if (auto read = value.getDefiningOp<sim::SimNetReadOp>()) {
    FailureOr<Value> net = rematerializeManagedInput(read.getNet());
    if (failed(net))
      return failure();
    return sim::SimNetReadOp::create(builder, read.getLoc(), read.getType(),
                                     *net)
        .getResult();
  }
  if (auto load = value.getDefiningOp<sim::SimArgumentRefLoadOp>()) {
    FailureOr<Value> input = rematerializeManagedInput(load.getReference());
    if (failed(input))
      return failure();
    return sim::SimArgumentRefLoadOp::create(builder, load.getLoc(),
                                             load.getResult().getType(), *input)
        .getResult();
  }
  if (auto upcast = value.getDefiningOp<sim::SimClassBuiltinUpcastOp>()) {
    FailureOr<Value> object = rematerializeManagedInput(upcast.getObject());
    if (failed(object))
      return failure();
    return sim::SimClassBuiltinUpcastOp::create(
               builder, upcast.getLoc(), upcast.getResult().getType(), *object)
        .getResult();
  }
  if (auto cast = value.getDefiningOp<sim::SimClassCastOp>()) {
    FailureOr<Value> object = rematerializeManagedInput(cast.getObject());
    if (failed(object))
      return failure();
    return sim::SimClassCastOp::create(builder, cast.getLoc(),
                                       cast.getResult().getType(), *object)
        .getResult();
  }
  if (dominatesCurrent(value))
    return value;
  Operation *source = value.getDefiningOp();
  if (!selectsElementsAgain || !source)
    return failure();
  if (isa<sim::SimAssocReadOp, sim::SimAssocTryReadOp>(source)) {
    // The array may be null at the wait, where it has no entry to read.
    FailureOr<Value> array = rematerializeManagedInput(source->getOperand(0));
    FailureOr<Value> key =
        succeeded(array) ? rematerializeManagedInput(source->getOperand(1))
                         : FailureOr<Value>(failure());
    if (failed(key))
      return failure();
    // A key with x or z bits reads the default (7.8.6). The statement warns.
    Location location = source->getLoc();
    Type type = source->getResult(0).getType();
    Block *ready = nullptr;
    if (isa<sim::LogicType>(key->getType())) {
      Block *known = addBlock();
      Block *unknown = addBlock();
      ready = addBlock();
      ready->addArgument(type, location);
      cf::CondBranchOp::create(builder, location,
                               splitKnownBits(*key, location).second, known,
                               ValueRange{}, unknown, ValueRange{});
      setCurrent(unknown);
      Value missing = createDefaultValue(builder, location, type);
      if (!missing)
        return failure();
      cf::BranchOp::create(builder, location, ready, ValueRange{missing});
      setCurrent(known);
    }
    FailureOr<Value> entry = loadAssocEntry(*array, *key, type, location);
    if (failed(entry) || !ready)
      return entry;
    cf::BranchOp::create(builder, location, ready, ValueRange{*entry});
    setCurrent(ready);
    return Value(ready->getArgument(0));
  }
  if (source->getNumRegions() || source->getNumResults() != 1 ||
      !(isMemoryEffectFree(source) ||
        isa<sim::SimContainerReadOp, sim::SimContainerSizeOp,
            sim::SimStringLiteralOp>(source)))
    return failure();
  IRMapping mapping;
  for (Value operand : source->getOperands()) {
    FailureOr<Value> input = rematerializeManagedInput(operand);
    if (failed(input))
      return failure();
    mapping.map(operand, *input);
  }
  return builder.clone(*source, mapping)->getResult(0);
}

bool UnitLowering::dominatesCurrent(Value value) {
  Block *definition = value.getParentBlock();
  if (definition->getParent() != current->getParent())
    return false;
  if (definition == current)
    return true;
  return DominanceInfo(function).dominates(definition, current);
}

FailureOr<Value> UnitLowering::rematerializeManagedWatch(Value dependency) {
  auto watch = dependency.getDefiningOp<sim::SimManagedWatchOp>();
  if (!watch)
    return dependency;
  FailureOr<Value> input = rematerializeManagedInput(watch.getInput());
  if (failed(input))
    return failure();
  return sim::SimManagedWatchOp::create(builder, watch.getLoc(),
                                        watch.getResult().getType(), *input,
                                        watch.getKind())
      .getResult();
}

FailureOr<Value> UnitLowering::rematerializeImplicitWatch(Value dependency) {
  llvm::SaveAndRestore<bool> selects(selectsElementsAgain, true);
  return rematerializeManagedWatch(dependency);
}

/// The variable or ref argument that `reference` selects a member or an element
/// of a fixed array from.
static Value getSelectedVariable(Value reference) {
  while (Operation *view = reference.getDefiningOp()) {
    if (auto element = dyn_cast<sim::SimReferencePathAggregateElementOp>(view))
      reference = element.getOwnerReference();
    else if (auto slice = dyn_cast<sim::SimReferencePathAggregateSliceOp>(view))
      reference = slice.getOwnerReference();
    else if (isa<sim::SimArgumentRefFromPathOp, sim::SimArgumentRefRetypeOp,
                 sim::SimArgumentRefFromRefOp, sim::SimRefSubelementOp,
                 sim::SimRefArrayElementOp>(view))
      reference = view->getOperand(0);
    else
      break;
  }
  return reference;
}

void UnitLowering::emitReportedReadsWait(ValueRange dependencies,
                                         Block *continuation,
                                         ArrayRef<Value> observers,
                                         ArrayRef<Value> initials) {
  Location location = function.getLoc();
  // A ref dependency names its actual through a capture (13.5.2).
  SmallVector<Value> watched;
  for (Value dependency : dependencies)
    if (isa<sim::ArgumentRefType>(dependency.getType()))
      watched.push_back(dependency);
  unsigned captureCount = watched.size();
  llvm::append_range(watched, dependencies);
  watched.push_back(sim::SimManagedWatchNullOp::create(builder, location));
  // The runtime evaluates the observer when something it depends on changes,
  // and each such change resumes the process.
  Type changed = builder.getI1Type();
  sim::SimFuncOp evaluator =
      outlineObserver((function.getSymName() + ".$reported_reads").str(),
                      "implicit sensitivity",
                      ValueRange(watched).take_front(captureCount).getTypes(),
                      changed, ObserverResult::Value, location);
  OpBuilder body = OpBuilder::atBlockEnd(&evaluator.getBody().front());
  Value resumes = arith::ConstantIntOp::create(body, location, 1, 1);
  sim::SimReturnOp::create(body, location, ValueRange{resumes});
  sim::mark<sim::metadata::Lowered>(evaluator);
  SmallVector<Value> waited{sim::SimObserverBindOp::create(
      builder, location, sim::ObserverType::get(function.getContext(), changed),
      evaluator.getSymName(), watched, captureCount)};
  llvm::append_range(waited, observers);
  waited.push_back(arith::ConstantIntOp::create(builder, location, 0, 1));
  llvm::append_range(waited, initials);
  SmallVector<int32_t> edges(1 + observers.size(),
                             static_cast<int32_t>(sim::EdgeKind::Change));
  SmallVector<int32_t> conditions(edges.size(), -1);
  auto wait = sim::SimSuspendObserveOp::create(
      builder, location, waited, 0, edges, conditions,
      schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, continuation);
  // A block's own writes do not wake always_comb or always_latch
  // (9.2.2.2.1), including writes to a container element.
  if (function.getEntryKind() == sim::EntryKind::AlwaysComb ||
      function.getEntryKind() == sim::EntryKind::AlwaysLatch)
    ::talos::schedule::set<schedule::metadata::ownUpdatesIgnoredWait>(
        wait, builder.getUnitAttr());
}

void UnitLowering::recordObjectPropertyReads(Value object, Location location) {
  auto handle = dyn_cast<sim::ClassHandleType>(object.getType());
  auto design = designOp;
  if (!observedDependencies || !handle || !design)
    return;
  llvm::SmallPtrSet<Attribute, 8> owners;
  for (auto declaration = lookupNearestSymbolFrom<sim::SimClassDeclOp>(
           function, handle.getClassName());
       declaration && owners.insert(declaration.getSymNameAttr()).second;
       declaration = declaration.getBaseAttr()
                         ? lookupNearestSymbolFrom<sim::SimClassDeclOp>(
                               function, declaration.getBaseAttr())
                         : sim::SimClassDeclOp{})
    ;
  for (auto field : snapshot.fields) {
    // Compiler-owned fields carry no source-visible value.
    std::optional<StringRef> name = field.getDebugName();
    if (field.getIsStatic() || (name && name->starts_with("__talos_")) ||
        !owners.contains(field.getOwnerAttr().getAttr()))
      continue;
    Type referenceType = sim::ManagedRefType::get(
        function.getContext(), field.getType(), handle.getClassName());
    Value reference = sim::SimClassFieldRefOp::create(
        builder, location, referenceType, object, field.getSymNameAttr());
    recordManagedRead(reference, location);
  }
}

void UnitLowering::recordImplicitEventActivationLocal(Value reference) {
  if (implicitEventActivationLocals)
    implicitEventActivationLocals->insert(reference);
}

void UnitLowering::recordManagedRead(Value reference, Location location) {
  if (!observedDependencies || !isa<sim::ManagedRefType>(reference.getType()))
    return;
  if (infersProceduralSensitivity()) {
    // In an instance task x, this.x and super.x name a variable on the
    // task's fixed receiver (8.9, 8.11, 9.4.2.2). Stop at that first field.
    auto field = reference.getDefiningOp<sim::SimClassFieldRefOp>();
    if (!observesImplicitEvent() || !field || !thisObject)
      return;
    Value object = field.getObject();
    while (auto cast = object.getDefiningOp<sim::SimClassCastOp>())
      object = cast.getObject();
    if (object != thisObject || !isa<BlockArgument>(object) ||
        isa<sim::ChandleType>(getReferenceElementType(reference)))
      return;
  }
  // Rebuilding an aggregate after a store loads its current contents.
  // That implementation load does not add a read to @* (9.4.2.2).
  if (observesImplicitEvent() &&
      (writingCapturedLValue || !implicitEventReadsTarget()))
    return;
  Value watch = sim::SimManagedWatchOp::create(
      builder, location, sim::ManagedWatchType::get(function.getContext()),
      reference, sim::ManagedWatchKind::Field);
  recordSensitivity(watch);
}

bool UnitLowering::observesBuiltinState() {
  return observedDependencies &&
         function.getEntryKind() != sim::EntryKind::AlwaysComb &&
         function.getEntryKind() != sim::EntryKind::AlwaysLatch &&
         calleeBodyReadsAreSensitive(/*task=*/false);
}

Value UnitLowering::staticRandomizationMode(uint64_t storage, Type type,
                                            Location location) {
  Type referenceType = sim::RefType::get(function.getContext(), type);
  // What a wait depends on has to be available where it suspends.
  if (observesBuiltinState())
    return getVirtualInterfaceHandle(storage, referenceType, location);
  return sim::SimContextStorageOp::create(
      builder, location, referenceType,
      function.getBody().front().getArgument(0),
      builder.getI64IntegerAttr(storage));
}

Value UnitLowering::loadRandomizationMode(Value reference, Location location) {
  bool observes = observesBuiltinState();
  if (auto managed = dyn_cast<sim::ManagedRefType>(reference.getType())) {
    if (observes)
      recordManagedRead(reference, location);
    return sim::SimManagedLoadOp::create(builder, location,
                                         managed.getElementType(), reference);
  }
  if (observes)
    recordSensitivity(reference);
  return sim::SimRefLoadOp::create(
      builder, location,
      cast<sim::RefType>(reference.getType()).getElementType(), reference);
}

void UnitLowering::recordCoverageRead(Location location) {
  if (!observesBuiltinState())
    return;
  Value design = arith::ConstantIntOp::create(builder, location, 0, 64);
  recordSensitivity(sim::SimManagedWatchOp::create(
      builder, location, sim::ManagedWatchType::get(function.getContext()),
      design, sim::ManagedWatchKind::Coverage));
}

/// Whether `reference` names storage that other processes can change: a
/// variable the unit captures, one a task or function body reaches through its
/// context, or with `locals` an automatic variable of the unit, which a process
/// it forks can change while it waits. A process with implicit sensitivity
/// does not wait on its own variables (IEEE 1800-2023 9.2.2.2.1).
static bool isProcessStorage(Value reference, sim::SimFuncOp function,
                             bool locals) {
  if (!isa<sim::RefType>(reference.getType()))
    return false;
  if (auto argument = dyn_cast<BlockArgument>(reference))
    return argument.getOwner() == &function.getBody().front();
  if (auto local = reference.getDefiningOp<sim::SimRefAllocOp>())
    return locals && local->getParentOfType<sim::SimFuncOp>() == function;
  auto storage = reference.getDefiningOp<sim::SimContextStorageOp>();
  return storage && storage->getBlock() == &function.getBody().front();
}

void UnitLowering::recordContainerSizeRead(Value container, Location location) {
  if (!observedDependencies || sensitivityExcluded ||
      !isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType,
           sim::MailboxType, sim::SemaphoreType>(container.getType()))
    return;
  // In-place changes notify the variable that owns the container (9.4.2.2).
  if (observesImplicitEvent())
    return;
  // ensureSequentialContainer/ensureAssocArray introduce a branch-local merge
  // value for the empty-container fallback. That value is right for the read,
  // but an implicit sensitivity wait must watch the current source handle on
  // every activation and therefore needs the stable pre-normalization path.
  while (auto source = materializedContainerSources.lookup(container))
    container = source;
  if (infersProceduralSensitivity() &&
      !isProcessStorage(getHoldingReference(container), function, false))
    return;
  for (Value recorded : *observedDependencies)
    if (auto existing = recorded.getDefiningOp<sim::SimManagedWatchOp>();
        existing &&
        existing.getKind() == sim::ManagedWatchKind::ContainerSize &&
        existing.getInput() == container)
      return;
  Value watch = sim::SimManagedWatchOp::create(
      builder, location, sim::ManagedWatchType::get(function.getContext()),
      container, sim::ManagedWatchKind::ContainerSize);
  recordSensitivity(watch);
}

/// Whether a value of `type` holds a dynamic array, queue or associative array
/// in place: as itself, or as an element or member of fixed unpacked storage.
static bool holdsContainer(Type type) {
  if (isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(type))
    return true;
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return holdsContainer(array.getElementType());
  if (!isa<sim::UnpackedStructType, sim::UnpackedUnionType>(type))
    return false;
  for (unsigned index = 0, count = sim::getAggregateNumElements(type);
       index < count; ++index)
    if (holdsContainer(sim::getAggregateElementType(type, index)))
      return true;
  return false;
}

void UnitLowering::recordEventTriggers(Value storage, Location location,
                                       DenseI64ArrayAttr windows,
                                       uint64_t offset) {
  Type type = getReferenceElementType(storage);
  if (!type || !holdsEvent(type))
    return;
  if (isa<sim::EventType>(type)) {
    FailureOr<Value> event = loadReference(storage, location);
    if (succeeded(event))
      recordSensitivity(sim::SimManagedWatchOp::create(
          builder, location, sim::ManagedWatchType::get(function.getContext()),
          *event, sim::ManagedWatchKind::Event));
    return;
  }
  for (unsigned index = 0, count = sim::getAggregateNumElements(type);
       index != count; ++index) {
    Type element = sim::getAggregateElementType(type, index);
    if (!holdsEvent(element))
      continue;
    auto part = sim::getAggregateProvenanceSubelement(type, index);
    if (!part)
      windows = {};
    uint64_t begin = part ? offset + part->first : 0;
    if (windows) {
      ArrayRef<int64_t> parts = windows;
      bool read = false;
      for (size_t at = 0; at < parts.size(); at += 2)
        read |= static_cast<uint64_t>(parts[at]) < begin + part->second &&
                begin < static_cast<uint64_t>(parts[at]) +
                            static_cast<uint64_t>(std::abs(parts[at + 1]));
      if (!read)
        continue;
    }
    auto member = sim::SimRefSubelementOp::create(
        builder, location, sim::RefType::get(function.getContext(), element),
        storage, builder.getDenseI64ArrayAttr({index}));
    recordEventTriggers(member, location, windows, begin);
  }
}

void UnitLowering::recordNamedEvents(Operation *operand, Value event) {
  if (!observedDependencies || sensitivityExcluded)
    return;
  Location location = getSemanticLocation(operand);
  auto watch = [&](Value named) {
    recordSensitivity(sim::SimManagedWatchOp::create(
        builder, location, sim::ManagedWatchType::get(function.getContext()),
        named, sim::ManagedWatchKind::Event));
  };
  Operation *base = operand;
  auto namesOwnObject = [](Operation *op) {
    auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(op);
    return named && (named.getReferencedPath().ends_with(".this") ||
                     named.getReferencedPath().ends_with("::this"));
  };
  bool ownField = false;
  while (isa<semantic::SVMemberAccessExpressionOp,
             semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp>(base)) {
    Operation *input = getChildren(base).front();
    auto type = input->getAttrOfType<TypeAttr>("semantic_type");
    if (isa<semantic::SVMemberAccessExpressionOp>(base) &&
        !sim::has<sim::metadata::StaticClassProperty>(base) && type &&
        isa<semantic::ClassHandleType, semantic::VirtualInterfaceType>(
            type.getValue())) {
      // A task's own object is no variable of the text (8.11).
      if (!namesOwnObject(input))
        return;
      ownField = true;
      break;
    }
    base = input;
  }
  auto path = base->getAttrOfType<StringAttr>("referenced_path");
  if (!path)
    return;
  ownField |= sim::has<sim::metadata::ClassField>(base);
  Value storage;
  if (ownField) {
    // always_comb has no object. @* watches a field of the running task's.
    if (!observesImplicitEvent())
      return;
    llvm::SaveAndRestore excluded(sensitivityExcluded, true);
    FailureOr<Value> field = lowerExpression(base, /*lvalue=*/true);
    if (failed(field))
      return;
    storage = *field;
  } else {
    storage = values.lookup(path.getValue());
    if (!storage)
      return;
    if (isa<sim::EventType>(storage.getType())) {
      watch(storage);
      return;
    }
    // A variable of the activation does not exist at the wait.
    if (implicitEventActivationLocals &&
        implicitEventActivationLocals->contains(storage))
      return;
    if (!observesImplicitEvent() && !isProcessStorage(storage, function, false))
      return;
  }
  Type type = getReferenceElementType(storage);
  if (type && holdsEvent(type) &&
      (isa<sim::RefType>(storage.getType()) || isa<sim::EventType>(type))) {
    // Only constant selects belong to the longest static prefix (11.5.3).
    DenseI64ArrayAttr windows;
    if (!observesImplicitEvent())
      for (Operation *part = operand; part != base && !windows;
           part = getChildren(part).front())
        if (auto window = getStaticReadWindow(part))
          windows = builder.getDenseI64ArrayAttr(
              {static_cast<int64_t>(window->offset),
               static_cast<int64_t>(window->width)});
    recordEventTriggers(storage, location, windows);
    return;
  }
  // An array of variable size, or an array in an object: watch the selected
  // event, if the program selects one here.
  if (event)
    watch(event);
}

LogicalResult UnitLowering::recordCalleeRead(Value capture, bool containers,
                                             DenseI64ArrayAttr windows,
                                             Location location) {
  if (infersProceduralSensitivity() && isa<sim::EventType>(capture.getType())) {
    recordSensitivity(sim::SimManagedWatchOp::create(
        builder, location, sim::ManagedWatchType::get(function.getContext()),
        capture, sim::ManagedWatchKind::Event));
    return success();
  }
  if (!observesImplicitSensitivity())
    windows = {};
  if (infersProceduralSensitivity() && isa<sim::RefType>(capture.getType()))
    recordEventTriggers(capture, location, windows);
  if (windows && windows.empty())
    return success();
  if (windows && infersProceduralSensitivity() &&
      isa_and_nonnull<sim::QueueType, sim::DynamicArrayType,
                      sim::AssocArrayType>(getReferenceElementType(capture))) {
    // Offsets into an array with no fixed shape count elements (11.5.3).
    uint64_t width = getWatchedElementWidth(getReferenceElementType(capture));
    for (int64_t i = 0; i < windows.size(); i += 2) {
      uint64_t low = static_cast<uint64_t>(windows[i + 1]) >> 32;
      uint64_t part = windows[i + 1] & UINT32_MAX;
      containerElements.push_back(
          {capture, nullptr, windows[i], /*offset=*/0, low,
           part == wholeContainerElement ? width : std::min(part, width)});
    }
    return success();
  }
  auto net = dyn_cast<sim::NetType>(capture.getType());
  auto argument = dyn_cast<BlockArgument>(capture);
  if (!windows || !argument ||
      argument.getOwner() != &function.getBody().front()) {
    recordSensitivity(capture);
  } else if (net && llvm::none_of(windows.asArrayRef(),
                                  [](int64_t n) { return n < 0; })) {
    ArrayRef<int64_t> parts = windows;
    SmallVector<sim::StorageView> views;
    bool planned = true;
    for (size_t part = 0; part < parts.size(); part += 2)
      planned = planned &&
                sim::planStorageViews(net.getElementType(), parts[part],
                                      parts[part + 1],
                                      sim::getPackedWidth(net.getElementType())
                                          ? UINT_MAX
                                          : maxSensitivityViews,
                                      views);
    if (!planned)
      recordSensitivity(capture);
    else
      for (const sim::StorageView &view : views)
        recordNetViewSensitivity(
            sim::createStorageView(builder, location, capture, view), capture);
  } else {
    llvm::SaveAndRestore recordsWindow(selectionRecordsReadWindow, true);
    recordSensitivity(capture);
    recordReadWindows(capture, windows);
  }
  auto reference = dyn_cast<sim::RefType>(capture.getType());
  if (!containers || !observedDependencies || !reference ||
      !holdsContainer(reference.getElementType()))
    return success();
  // The function may read elements of the containers the capture holds. An
  // element select is a static prefix (IEEE 1800-2023 11.5.3), and an element
  // changes in place, without a change of the handle the capture holds: watch
  // each container, as a direct read of it does (9.2.2.2.1).
  return recordContainerContentsRead(capture, "calls a function that may read",
                                     location, windows);
}

bool UnitLowering::isReferenceFormal(Value reference) {
  auto argument = dyn_cast<BlockArgument>(reference);
  return argument && isa<sim::ArgumentRefType>(reference.getType()) &&
         argument.getOwner() == &function.getBody().front();
}

void UnitLowering::recordArgumentRead(Value reference) {
  if (observesImplicitEvent() &&
      isa<sim::ArgumentRefType, sim::ReferencePathType>(reference.getType()))
    if (Value formal = getSelectedVariable(reference);
        isReferenceFormal(formal))
      reference = formal;
  if (isa<sim::ArgumentRefType>(reference.getType()))
    recordSensitivity(reference);
}

bool UnitLowering::observesImplicitSensitivity() const {
  return observedDependencies &&
         (observedDependencies == implicitProcessDependencySet ||
          observedDependencies == implicitEventDependencies);
}

bool UnitLowering::infersProceduralSensitivity() {
  return observesImplicitSensitivity() &&
         (observedDependencies == implicitEventDependencies ||
          function.getEntryKind() == sim::EntryKind::AlwaysComb ||
          function.getEntryKind() == sim::EntryKind::AlwaysLatch);
}

bool UnitLowering::observesImplicitEvent() const {
  return !sensitivityExcluded && implicitEventDependencies &&
         observedDependencies == implicitEventDependencies;
}

bool UnitLowering::implicitEventReadsTarget() const {
  return sensitiveImplicitEventWriteTarget ||
         (!capturingWriteTarget && !capturingUpdateTarget);
}

LogicalResult UnitLowering::recordImplicitEventCallTarget(Value reference,
                                                          Location location) {
  if (!observesImplicitEvent() || !reference)
    return success();
  if (isa<sim::ManagedRefType>(reference.getType()))
    recordManagedRead(reference, location);
  else if (isa<sim::ArgumentRefType>(reference.getType()))
    recordArgumentRead(reference);
  else
    recordSensitivity(reference);
  return success();
}

/// The load a value comes from, the reference it loads, and the constant path
/// selected in it by ref.subelement before the load and aggregate.extract
/// after it.
struct LoadedPath {
  sim::SimRefLoadOp load;
  Value reference;
  SmallVector<int64_t> path;
};
static std::optional<LoadedPath> getLoadedPath(Value value) {
  SmallVector<int64_t> path;
  while (auto extract = value.getDefiningOp<sim::SimAggregateExtractOp>()) {
    path.insert(path.begin(), extract.getIndex());
    value = extract.getInput();
  }
  auto load = value.getDefiningOp<sim::SimRefLoadOp>();
  if (!load)
    return std::nullopt;
  Value reference = load.getReference();
  while (auto select = reference.getDefiningOp<sim::SimRefSubelementOp>()) {
    ArrayRef<int64_t> indices = select.getIndices();
    path.insert(path.begin(), indices.begin(), indices.end());
    reference = select.getInput();
  }
  return LoadedPath{load, reference, std::move(path)};
}

bool UnitLowering::computesSameValue(Value left, Value right, Block *block,
                                     Operation *start) {
  if (left == right)
    return true;
  auto atWait = [&](Operation *operation) {
    return operation->getBlock() == block &&
           (!start || start->isBeforeInBlock(operation));
  };
  // Selecting before or after the load reads the same element.
  if (left.getType() == right.getType())
    if (auto leftPath = getLoadedPath(left))
      if (auto rightPath = getLoadedPath(right))
        return atWait(leftPath->load) && atWait(rightPath->load) &&
               leftPath->path == rightPath->path &&
               computesSameValue(leftPath->reference, rightPath->reference,
                                 block, start);
  auto leftResult = dyn_cast<OpResult>(left);
  auto rightResult = dyn_cast<OpResult>(right);
  if (!leftResult || !rightResult || left.getType() != right.getType() ||
      leftResult.getResultNumber() != rightResult.getResultNumber())
    return false;
  Operation *leftOp = leftResult.getOwner();
  Operation *rightOp = rightResult.getOwner();
  if (leftOp->getName() != rightOp->getName() ||
      leftOp->getAttrDictionary() != rightOp->getAttrDictionary() ||
      leftOp->getNumOperands() != rightOp->getNumOperands() ||
      leftOp->getNumRegions() || rightOp->getNumRegions())
    return false;
  if (!isMemoryEffectFree(leftOp) && (!atWait(leftOp) || !atWait(rightOp)))
    return false;
  return llvm::all_of(llvm::zip_equal(leftOp->getOperands(),
                                      rightOp->getOperands()),
                      [&](auto operands) {
                        return computesSameValue(std::get<0>(operands),
                                                 std::get<1>(operands), block,
                                                 start);
                      });
}

bool UnitLowering::isVirtualInterfaceSelection(Value reference) {
  auto merged = dyn_cast<BlockArgument>(reference);
  return merged && isa<sim::RefType>(reference.getType()) &&
         merged.getOwner() != &function.getBody().front();
}

Value UnitLowering::getHoldingReference(Value container) {
  while (true) {
    container = getStoredElement(container);
    Operation *source = container.getDefiningOp();
    if (!isa_and_nonnull<sim::SimAggregateExtractOp, sim::SimArrayDynExtractOp,
                         sim::SimContainerReadOp, sim::SimAssocReadOp,
                         sim::SimAssocTryReadOp, sim::SimRefLoadOp,
                         sim::SimRefSubelementOp, sim::SimRefArrayElementOp>(
            source))
      return container;
    container = source->getOperand(0);
  }
}

FailureOr<Value> UnitLowering::watchWholeContainerRead(Operation *op,
                                                       FailureOr<Value> value,
                                                       bool lvalue) {
  if (failed(value) || !observedDependencies || sensitivityExcluded ||
      observesImplicitEvent())
    return value;
  // A select of the value reads only what it selects, and watches that.
  auto isSelect = [](Operation *operation) {
    return isa_and_nonnull<semantic::SVMemberAccessExpressionOp,
                           semantic::SVRangeSelectExpressionOp,
                           semantic::SVElementSelectExpressionOp>(operation);
  };
  Operation *parent = op->getParentOp();
  if (isSelect(parent) && &parent->getRegion(0).front().front() == op)
    return value;
  if (lvalue || !holdsContainer((*value).getType()))
    return value;
  auto captured = [&](Value reference) {
    return isProcessStorage(reference, function,
                            !observesImplicitSensitivity());
  };
  Location location = getSemanticLocation(op);
  auto watch = [&](Value reference) -> FailureOr<Value> {
    if (failed(recordContainerContentsRead(reference, "reads", location)))
      return failure();
    return value;
  };
  // A whole dynamic array read reads its elements, which change in place,
  // without a change of the handle that holds it: watch them, as a read of
  // one element does (IEEE 1800-2023 9.2.2.2.1, 9.4.2.2, 11.5.3). So does an
  // event expression, a wait condition or the value of a procedural
  // continuous assignment, which change with what they read (9.4.2, 9.4.3,
  // 10.6). The watch is made again at the wait, through the selects of the
  // variable read. Select through the reference the value is loaded from, as
  // the value is selected after the load.
  Value source = getStoredElement(*value);
  SmallVector<Operation *> selects;
  while (isa_and_nonnull<sim::SimAggregateExtractOp, sim::SimArrayDynExtractOp>(
      source.getDefiningOp())) {
    selects.push_back(source.getDefiningOp());
    source = getStoredElement(selects.back()->getOperand(0));
  }
  // A ref argument names storage whose dynamic arrays change in place too
  // (13.5.2): watch those in the value read through it.
  if (source.getDefiningOp<sim::SimArgumentRefLoadOp>()) {
    if (failed(recordHeldContainersRead(*value, location)))
      return failure();
    return value;
  }
  // A class property can hold a dynamic array directly or inside an aggregate;
  // elements of those arrays change in place (IEEE 1800-2023 8.4, 9.2.2.2.1).
  if (source.getDefiningOp<sim::SimManagedLoadOp>()) {
    if (failed(recordHeldContainersRead(*value, location)))
      return failure();
    return value;
  }
  Value selected;
  if (auto load = source.getDefiningOp<sim::SimRefLoadOp>()) {
    selected = load.getReference();
    for (Operation *select : llvm::reverse(selects)) {
      auto type = sim::RefType::get(function.getContext(),
                                    select->getResult(0).getType());
      if (auto extract = dyn_cast<sim::SimAggregateExtractOp>(select))
        selected = sim::SimRefSubelementOp::create(
            builder, location, type, selected,
            builder.getDenseI64ArrayAttr(
                {static_cast<int64_t>(extract.getIndex())}));
      else
        selected = sim::SimRefArrayElementOp::create(
            builder, location, type, selected,
            cast<sim::SimArrayDynExtractOp>(select).getIndex());
    }
  }
  Value root = selected;
  while (root)
    if (auto select = root.getDefiningOp<sim::SimRefSubelementOp>())
      root = select.getInput();
    else
      break;
  if (root && captured(root))
    return watch(selected);
  // Only an expression observer follows a virtual member (25.9).
  if (root && isVirtualInterfaceSelection(root))
    return infersProceduralSensitivity() ? value : watch(selected);
  // A dynamic select reads every element of the static prefix, even if
  // the array holds more containers than would fit in one word (11.5.3).
  Operation *base = op;
  while (isSelect(base)) {
    SmallVector<Operation *> children = getChildren(base);
    if (children.empty())
      return value;
    base = children.front();
  }
  std::optional<StringRef> path;
  if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(base))
    path = named.getReferencedPath();
  else if (auto hierarchical =
               dyn_cast<semantic::SVHierarchicalValueExpressionOp>(base))
    path = hierarchical.getReferencedPath();
  Value variable = path ? values.lookup(*path) : Value{};
  if (!variable || !captured(variable))
    return value;
  return watch(variable);
}

LogicalResult
UnitLowering::recordContainerContentsRead(Value reference, StringRef reader,
                                          Location location,
                                          DenseI64ArrayAttr windows) {
  auto type = dyn_cast<sim::RefType>(reference.getType());
  if (!observedDependencies || !type || !holdsContainer(type.getElementType()))
    return success();
  if (observesImplicitEvent())
    return success();
  StringRef watcher = observesImplicitSensitivity()
                          ? "a process with implicit sensitivity "
                          : "an expression watched for changes ";
  auto readsPart = [&](uint64_t offset, std::optional<uint64_t> width) {
    if (!windows || !width)
      return true;
    ArrayRef<int64_t> parts = windows;
    for (size_t part = 0; part < parts.size(); part += 2)
      if (offset < static_cast<uint64_t>(parts[part] + parts[part + 1]) &&
          static_cast<uint64_t>(parts[part]) < offset + *width)
        return true;
    return false;
  };
  std::function<LogicalResult(Value, uint64_t)> watch = [&](Value reference,
                                                            uint64_t offset) {
    Type type = cast<sim::RefType>(reference.getType()).getElementType();
    if (!readsPart(offset, sim::getElementStorageSpan(type)))
      return success();
    if (isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
            type)) {
      recordContainerSizeRead(
          sim::SimRefLoadOp::create(builder, location, type, reference),
          location);
      return success();
    }
    // A tagged union keeps each member in storage of its own (7.3).
    if (auto unionType = dyn_cast<sim::UnpackedUnionType>(type);
        unionType && !unionType.getIsTagged())
      return emitError(location)
                 << watcher << reader
                 << " a dynamic array held in a union; it cannot be watched",
             failure();
    for (unsigned index = 0, count = sim::getAggregateNumElements(type);
         index < count; ++index) {
      Type element = sim::getAggregateElementType(type, index);
      if (!holdsContainer(element))
        continue;
      Value selected = sim::SimRefSubelementOp::create(
          builder, location, sim::RefType::get(function.getContext(), element),
          reference, builder.getDenseI64ArrayAttr({index}));
      auto part = sim::getAggregateProvenanceSubelement(type, index);
      if (!part)
        windows = {};
      if (failed(watch(selected, part ? offset + part->first : 0)))
        return failure();
    }
    return success();
  };
  return watch(reference, 0);
}

LogicalResult UnitLowering::recordHeldContainersRead(Value value,
                                                     Location location) {
  if (!observedDependencies || sensitivityExcluded ||
      !holdsContainer(value.getType()))
    return success();
  if (observesImplicitEvent())
    return success();
  StringRef watcher = observesImplicitSensitivity()
                          ? "a process with implicit sensitivity "
                          : "an expression watched for changes ";
  std::function<LogicalResult(Value)> watch = [&](Value held) {
    Type type = held.getType();
    if (isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
            type)) {
      recordContainerSizeRead(held, location);
      return success();
    }
    if (isa<sim::UnpackedUnionType>(type))
      return emitError(location)
                 << watcher
                 << "reads a dynamic array held in a union through a ref "
                    "argument; it cannot be watched",
             failure();
    for (unsigned index = 0, count = sim::getAggregateNumElements(type);
         index < count; ++index) {
      Type element = sim::getAggregateElementType(type, index);
      if (!holdsContainer(element))
        continue;
      Value selected = sim::SimAggregateExtractOp::create(builder, location,
                                                          element, held, index);
      if (failed(watch(selected)))
        return failure();
    }
    return success();
  };
  return watch(value);
}

UnitLowering::ReferenceWindow UnitLowering::getReferenceWindow(Value value) {
  std::optional<uint64_t> width = sim::getElementStorageSpan(value.getType());
  uint64_t offset = 0;
  bool whole = !width;
  // A select with a dynamic index may name any part of its input. The longest
  // static prefix ends there (IEEE 1800-2023 11.5.3), so `m[1][i]` names all
  // of `m[1]` and nothing of `m[0]`.
  auto widenTo = [&](Value input) {
    value = input;
    width = sim::getElementStorageSpan(input.getType());
    offset = 0;
    whole = !width;
  };
  while (true) {
    if (auto extract = value.getDefiningOp<sim::SimRefExtractOp>()) {
      offset += extract.getLowBit();
      value = extract.getInput();
      continue;
    }
    if (auto extract = value.getDefiningOp<sim::SimRefSubelementOp>()) {
      Type type = extract.getInput().getType().getElementType();
      for (int64_t index : extract.getIndices()) {
        auto child = sim::getAggregateProvenanceSubelement(type, index);
        if (index < 0 || !child) {
          whole = true;
          break;
        }
        offset += child->first;
        type = sim::getAggregateElementType(type, index);
      }
      value = extract.getInput();
      continue;
    }
    if (auto extract = value.getDefiningOp<sim::SimRefDynExtractOp>()) {
      widenTo(extract.getInput());
      continue;
    }
    if (auto extract = value.getDefiningOp<sim::SimRefArrayElementOp>()) {
      widenTo(extract.getInput());
      continue;
    }
    break;
  }
  if (whole)
    return {value, 0, UINT64_MAX};
  return {value, offset, *width};
}

void UnitLowering::recordImplicitWrite(Value value, bool nonblocking) {
  if (!observedWrites || !value || writtenBitsRecorded)
    return;
  // Match a write through a view with reads of the captured declaration-level
  // reference.
  ReferenceWindow window = getReferenceWindow(value);
  if (!isa<sim::RefType>(window.root.getType()))
    return;
  (*observedWrites)[window.root].push_back({window.offset, window.width});
  if (nonblocking)
    observedNonblockingWrites.insert(window.root);
}

bool UnitLowering::recordImplicitMemberWrite(Value reference,
                                             unsigned ordinal,
                                             bool nonblocking) {
  if (writtenBitsRecorded)
    return true;
  if (!observedWrites || !reference)
    return false;
  // A union is one piece of storage that each member names (IEEE 1800-2023
  // 7.3): writing one member writes all of it. A window widened past a
  // dynamic index names some element, not this one.
  auto type = dyn_cast<sim::RefType>(reference.getType());
  ReferenceWindow window = getReferenceWindow(reference);
  if (!type || isa<sim::UnpackedUnionType>(type.getElementType()) ||
      !isa<sim::RefType>(window.root.getType()) ||
      window.width != sim::getElementStorageSpan(reference.getType()))
    return false;
  auto member =
      sim::getAggregateProvenanceSubelement(type.getElementType(), ordinal);
  std::optional<uint64_t> width = sim::getElementStorageSpan(
      sim::getAggregateElementType(type.getElementType(), ordinal));
  if (!member || !width)
    return false;
  (*observedWrites)[window.root].push_back(
      {window.offset + member->first, *width});
  if (nonblocking)
    observedNonblockingWrites.insert(window.root);
  return true;
}

bool UnitLowering::recordPartWrite(const CapturedLValue &target,
                                   bool nonblocking) {
  if (!observedWrites || writtenBitsRecorded ||
      (nonblocking && !observeNonblockingWrites))
    return false;
  // A dynamic reference cannot tell which bits its source selects at
  // elaboration. Use the same prefix as for a read (9.2.2.2.1, 11.5.3).
  if (target.semanticNode && hasRuntimePrefixIndex(target.semanticNode)) {
    // In a[f(1)][j], a variable j leaves a[f(1)] as the prefix.
    for (Operation *select = target.semanticNode;
         isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp>(select);
         select = getChildren(select).front()) {
      auto part = getStaticReadWindow(select);
      if (!part || !part->reference ||
          !isa<sim::RefType>(part->reference.getType()))
        continue;
      (*observedWrites)[part->reference].push_back({part->offset, part->width});
      if (nonblocking)
        observedNonblockingWrites.insert(part->reference);
      return true;
    }
  }
  SmallVector<const CapturedLValue *> levels;
  bool inUnion = false;
  const CapturedLValue *level = &target;
  for (; level->kind != CapturedLValue::Kind::Reference;
       level = &level->children.front()) {
    if (level->children.size() != 1)
      return false;
    levels.push_back(level);
    if (auto choice =
            dyn_cast<sim::UnpackedUnionType>(level->children.front().type))
      inUnion |= !choice.getIsTagged();
  }
  if (!inUnion || !level->reference ||
      !isa<sim::RefType>(level->reference.getType()))
    return false;
  ReferenceWindow window = getReferenceWindow(level->reference);
  if (!isa<sim::RefType>(window.root.getType()))
    return false;
  // The longest static prefix (IEEE 1800-2023 11.5.3) ends at the first select
  // with a dynamic index. A tagged union is written with its tag.
  if (window.width == sim::getElementStorageSpan(level->reference.getType()))
    for (const CapturedLValue *part : llvm::reverse(levels)) {
      Type parent = part->children.front().type;
      if (part->kind == CapturedLValue::Kind::PackedValueSlice) {
        std::optional<unsigned> width = sim::getPackedWidth(part->type);
        if (part->index || part->padding || !width)
          break;
        window.offset += part->lowBit;
        window.width = *width;
        continue;
      }
      auto choice = dyn_cast<sim::UnpackedUnionType>(parent);
      if (part->kind != CapturedLValue::Kind::AggregateElement ||
          (choice && choice.getIsTagged()))
        break;
      auto member =
          sim::getAggregateProvenanceSubelement(parent, part->ordinal);
      std::optional<uint64_t> width = sim::getProvenanceSpan(part->type);
      if (!member || !width)
        break;
      window.offset += member->first;
      window.width = *width;
    }
  (*observedWrites)[window.root].push_back({window.offset, window.width});
  if (nonblocking)
    observedNonblockingWrites.insert(window.root);
  return true;
}

// Only a variable that an implicit event control can name needs a second
// notification for an in-place mutation. Keep unknown owners (9.4.2.2).
Value UnitLowering::containerEpoch(Value reference, Value container,
                                   Location location) {
  if (!loweringInputs.hasImplicitEvent || !reference)
    return {};
  if (!loweringInputs.waitsThroughArgument &&
      isa<sim::RefType>(reference.getType())) {
    Value root = getReferenceWindow(reference).root;
    std::optional<uint64_t> id;
    if (auto storage = root.getDefiningOp<sim::SimContextStorageOp>())
      id = storage.getId();
    else if (auto arg = dyn_cast<BlockArgument>(root);
             arg && arg.getOwner() == &function.getBody().front())
      if (auto descriptor = function.getArgAttrOfType<IntegerAttr>(
              arg.getArgNumber(), sim::metadata::DescriptorId::getNameStr()))
        id = descriptor.getUInt();
    if (id && !loweringInputs.implicitEventStorage.contains(*id) &&
        !snapshot.interfaceStorage.contains(*id))
      return {};
  }
  return sim::SimContainerEpochOp::create(builder, location, container);
}

Value UnitLowering::containerOwnerReference(const CapturedLValue &lvalue) {
  const CapturedLValue *at = &lvalue;
  while (at->kind != CapturedLValue::Kind::Reference &&
         at->children.size() == 1)
    at = &at->children.front();
  if (at->kind != CapturedLValue::Kind::Reference || !at->reference)
    return {};
  Value reference = at->reference;
  while (reference) {
    if (auto op = reference.getDefiningOp<sim::SimArgumentRefFromRefOp>()) {
      reference = op.getInput();
      continue;
    }
    if (auto op = reference.getDefiningOp<sim::SimArgumentRefFromManagedOp>()) {
      reference = op.getInput();
      continue;
    }
    if (auto op = reference.getDefiningOp<sim::SimArgumentRefFromPathOp>()) {
      reference = op.getInput();
      continue;
    }
    if (auto op = reference.getDefiningOp<sim::SimArgumentRefRetypeOp>()) {
      reference = op.getInput();
      continue;
    }
    if (auto op = reference.getDefiningOp<sim::SimReferencePathIndexOp>()) {
      reference = op.getOwnerReference();
      continue;
    }
    if (auto op = reference.getDefiningOp<sim::SimReferencePathAssocOp>()) {
      reference = op.getOwnerReference();
      continue;
    }
    if (auto op =
            reference.getDefiningOp<sim::SimReferencePathAggregateElementOp>()) {
      reference = op.getOwnerReference();
      continue;
    }
    if (auto op =
            reference.getDefiningOp<sim::SimReferencePathAggregateSliceOp>()) {
      reference = op.getOwnerReference();
      continue;
    }
    break;
  }
  if (reference && isa<sim::RefType, sim::ManagedRefType, sim::ArgumentRefType>(
                       reference.getType()))
    return reference;
  return {};
}

void UnitLowering::recordWholeContainerWrite(Value reference,
                                             bool nonblocking) {
  if (!observedWrites || !reference ||
      (nonblocking && !observeNonblockingWrites))
    return;
  auto type = dyn_cast<sim::RefType>(reference.getType());
  ReferenceWindow window = getReferenceWindow(reference);
  if (type && holdsContainer(type.getElementType()) &&
      isa<sim::RefType>(window.root.getType()))
    wholeContainerWrites[window.root].push_back({window.offset, window.width});
}

void UnitLowering::recordCalleePartWrite(Value value, bool nonblocking) {
  if (!observedWrites || !value)
    return;
  ReferenceWindow window = getReferenceWindow(value);
  if (isa<sim::RefType>(window.root.getType()))
    calleePartWrites[window.root] |= nonblocking;
}

void UnitLowering::shareInterfaceMemberWrites(
    llvm::MapVector<Value, ReferenceWindows> &writes) {
  if (virtualInterfaceStorageHandles.empty())
    return;
  // A member of a single instance is the one that every handle selects.
  llvm::DenseSet<uint64_t> soleInstances;
  for (const auto &member : virtualInterfaceStorageMembers)
    if (member.second.size() == 1)
      soleInstances.insert(member.second.front().second);
  auto windowsOf = [&](Value reference) {
    auto found = writes.find(reference);
    return found != writes.end() ? found->second : ReferenceWindows{};
  };
  auto share = [&](Value from, Value to, const ReferenceWindows &windows,
                   bool certain) {
    bool nonblocking = observedNonblockingWrites.contains(from);
    auto part = calleePartWrites.find(from);
    bool writesPart = part != calleePartWrites.end();
    bool partNonblocking = writesPart && part->second;
    if (certain) {
      if (!windows.empty())
        llvm::append_range(writes[to], windows);
      if (nonblocking)
        observedNonblockingWrites.insert(to);
      if (auto whole = wholeContainerWrites.find(from);
          whole != wholeContainerWrites.end()) {
        ReferenceWindows containers = whole->second;
        llvm::append_range(wholeContainerWrites[to], containers);
      }
      if (writesPart)
        calleePartWrites[to] |= partNonblocking;
    } else if ((!windows.empty() && !nonblocking) ||
               (writesPart && !partNonblocking)) {
      // The handle may select another instance: watch the variable, without
      // waking on what the process stores itself.
      calleePartWrites.try_emplace(to, false);
    }
  };
  Block &entry = function.getBody().front();
  for (BlockArgument argument : entry.getArguments()) {
    auto descriptor = function.getArgAttrOfType<IntegerAttr>(
        argument.getArgNumber(), sim::metadata::DescriptorId::getNameStr());
    if (!descriptor || !isa<sim::RefType>(argument.getType()))
      continue;
    uint64_t id = descriptor.getValue().getZExtValue();
    Value handle = virtualInterfaceStorageHandles.lookup(id);
    if (!handle || handle.getType() != argument.getType())
      continue;
    ReferenceWindows named = windowsOf(argument), selected = windowsOf(handle);
    bool namedPart = calleePartWrites.contains(argument);
    if (!selected.empty() || calleePartWrites.contains(handle))
      share(handle, argument, selected, soleInstances.contains(id));
    if (!named.empty() || namedPart)
      share(argument, handle, named, /*certain=*/true);
    if (selectedNonblockingWrites.contains(argument)) {
      writes[handle].push_back({0, UINT64_MAX});
      observedNonblockingWrites.insert(handle);
    }
  }
}

LogicalResult UnitLowering::recordReferenceRead(Value reference,
                                                Location location,
                                                bool reportingCall) {
  // A reference to an element of a queue, dynamic or associative array is
  // made from that array and from the variable that holds it: a change to
  // either changes what the subroutine reads through the reference (IEEE
  // 1800-2023 9.2.2.2.1, 9.4.2.2). Watch the arrays held within other arrays
  // here; the variable, and the arrays it holds, are watched below as if it
  // were passed itself.
  // `part` is what the actual selects of the variable, up to an element of an
  // array that is watched here.
  Value part = reference;
  while (Operation *definition = reference.getDefiningOp()) {
    Value container, owner;
    if (auto index = dyn_cast<sim::SimReferencePathIndexOp>(definition)) {
      container = index.getContainer();
      owner = index.getOwnerReference();
    } else if (auto element =
                   dyn_cast<sim::SimReferencePathAssocOp>(definition)) {
      container = element.getArray();
      owner = element.getOwnerReference();
    } else if (auto element = dyn_cast<sim::SimReferencePathAggregateElementOp>(
                   definition)) {
      owner = element.getOwnerReference();
    } else if (auto slice = dyn_cast<sim::SimReferencePathAggregateSliceOp>(
                   definition)) {
      owner = slice.getOwnerReference();
    } else if (auto view =
                   dyn_cast<sim::SimArgumentRefFromPathOp>(definition)) {
      owner = view.getInput();
    } else if (auto view = dyn_cast<sim::SimArgumentRefRetypeOp>(definition)) {
      owner = view.getInput();
    } else if (auto view = dyn_cast<sim::SimArgumentRefFromRefOp>(definition)) {
      owner = view.getInput();
    } else if (auto view =
                   dyn_cast<sim::SimArgumentRefFromManagedOp>(definition)) {
      owner = view.getInput();
    } else {
      break;
    }
    if (container && !sensitivityExcluded &&
        !(owner && owner.getDefiningOp<sim::SimArgumentRefFromRefOp>()))
      recordContainerSizeRead(container, location);
    if (!owner)
      break;
    if (container)
      part = owner;
    reference = owner;
    if (isa<sim::RefType>(reference.getType()))
      break;
  }
  // The caller sees the property behind the alias (IEEE 1800-2023 13.5.2).
  // In an event or wait the reporting callee watches the containers it
  // actually loads, including through aggregate selects (9.4.2, 9.4.3).
  // A process with implicit sensitivity watches those of the selected part
  // (9.2.2.2.1, 9.4.2.2). The others in the property are unrelated.
  if (auto type = dyn_cast<sim::ManagedRefType>(reference.getType())) {
    if (sensitivityExcluded || !observedDependencies)
      return success();
    recordManagedRead(reference, location);
    if (infersProceduralSensitivity())
      return success();
    if (reportingCall || !holdsContainer(getReferenceElementType(part)))
      return success();
    // Select from the value of the property: a wait can evaluate that again.
    Value held = sim::SimManagedLoadOp::create(
        builder, location, type.getElementType(), reference);
    for (const ReadSelect &select : getReadSelects(part)) {
      if (select.input != held.getType() ||
          !isa<sim::UnpackedStructType, sim::UnpackedArrayType>(select.input))
        break;
      if (select.index)
        held = sim::SimArrayDynExtractOp::create(
            builder, location, select.result, held, select.index);
      else
        held = sim::SimAggregateExtractOp::create(
            builder, location, select.result, held, select.ordinal);
    }
    return recordHeldContainersRead(held, location);
  }
  // The actual of a ref argument that is passed on is not known here.
  if (observesImplicitEvent() && isReferenceFormal(reference)) {
    recordSensitivity(reference);
    return success();
  }
  // A wait watches the captured declaration: a view made to pass a reference
  // need not dominate it.
  ReferenceWindow window = getReferenceWindow(reference);
  if (sensitivityExcluded || !isa<sim::RefType>(window.root.getType()))
    return success();
  referenceActuals.insert(window.root);
  {
    llvm::SaveAndRestore recordsWindow(selectionRecordsReadWindow, true);
    recordSensitivity(window.root);
    if (!recordsWindow.get())
      sensitivityReadWindows[window.root].push_back(
          {window.offset, window.width});
  }
  // The subroutine may read the elements of a dynamic array it gets, which
  // change in place (IEEE 1800-2023 9.2.2.2.1). Past a dynamic index, the
  // longest static prefix is the declaration's (11.5.3).
  auto type = dyn_cast<sim::RefType>(reference.getType());
  Value root = window.root;
  if (!observedDependencies || !type ||
      !holdsContainer(type.getElementType()) ||
      !isProcessStorage(root, function, !observesImplicitSensitivity()))
    return success();
  bool exact = window.width == sim::getElementStorageSpan(type);
  return recordContainerContentsRead(exact ? reference : window.root,
                                     "passes by reference", location);
}

Value UnitLowering::createReadWindowView(Value reference, Type scalar,
                                         uint64_t offset, uint64_t width) {
  MLIRContext *context = function.getContext();
  Type window = isa<sim::LogicType>(scalar)
                    ? Type(sim::LogicType::get(context, width))
                    : Type(IntegerType::get(context, width));
  return sim::SimRefExtractOp::create(
      builder, function.getLoc(), sim::RefType::get(context, window), reference,
      builder.getI64IntegerAttr(offset));
}

FailureOr<Value> UnitLowering::bindObserver(
    Operation *expression, ValueRange dynamicDependencies,
    bool includeStaticDependencies, const llvm::StringMap<Value> *overrides,
    bool narrowStaticDependencies) {
  Location location = getSemanticLocation(expression);
  auto evaluator = sim::get<sim::metadata::Observer>(expression);
  auto capturePaths = sim::get<sim::metadata::ObserverCaptures>(expression);
  auto dependencyPaths =
      sim::get<sim::metadata::ObserverDependencies>(expression);
  auto resultKind = sim::get<sim::metadata::ObserverResult>(expression);
  if (!evaluator || !capturePaths || !dependencyPaths || !resultKind) {
    emitError(location) << "computed timing expression has no observer binding";
    return failure();
  }
  std::optional<ObserverResult> parsedResult = parseObserverResult(resultKind);
  if (!parsedResult) {
    emitError(location) << "unknown observer result kind "
                        << resultKind.getValue().getZExtValue();
    return failure();
  }
  if ((*parsedResult == ObserverResult::Differs &&
       !(overrides && overrides->contains(displayedValuePath))) ||
      (*parsedResult == ObserverResult::Flips &&
       !(overrides && overrides->contains(latestValuePath)))) {
    emitError(location)
        << "an event expression with a string value is not supported here";
    return failure();
  }
  SmallVector<Value> captures;
  SmallVector<Value> dependencies;
  auto resolve = [&](Attribute pathAttr) -> FailureOr<Value> {
    auto path = dyn_cast<StringAttr>(pathAttr);
    if (!path)
      return emitError(location) << "observer path is not a string", failure();
    Value value = overrides ? overrides->lookup(path.getValue()) : Value{};
    if (!value && !observerCaptureOverrides.empty())
      value = observerCaptureOverrides.lookup(path.getValue());
    if (!value)
      value = values.lookup(path.getValue());
    if (!value)
      value = lvalues.lookup(path.getValue());
    if (!value)
      return emitError(location)
                 << "observer capture has no frozen local binding: "
                 << path.getValue(),
             failure();
    return value;
  };
  const auto *callable = snapshot.getCallable(evaluator);
  for (auto [index, path] : llvm::enumerate(capturePaths)) {
    FailureOr<Value> value = resolve(path);
    if (failed(value))
      return failure();
    auto inputs = callable ? callable->type.getInputs() : ArrayRef<Type>{};
    auto cell = index + 1 < inputs.size()
                    ? dyn_cast<sim::RefType>(inputs[index + 1])
                    : sim::RefType{};
    if (cell && cell.getElementType() == (*value).getType()) {
      // Each activation can suspend at this @ only once at a time (14.15).
      // Reuse its index cell on re-entry. A disable can bypass every
      // release in a named block while the activation continues (9.6.2).
      StringRef key = cast<StringAttr>(path).getValue();
      if (key.starts_with(clockingIndexPrefix)) {
        OpBuilder entry = OpBuilder::atBlockBegin(&function.getBody().front());
        Value initial =
            createDefaultValue(entry, location, cell.getElementType());
        if (!initial)
          return emitError(location) << "cannot initialize clocking index cell",
                 failure();
        Value storage =
            sim::SimRefAllocOp::create(entry, location, cell, initial);
        sim::SimRefStoreOp::create(builder, location, *value, storage);
        captures.push_back(storage);
        continue;
      }
      // A fork branch holds a foreach iterator, of any key type, as a value
      // (12.7.3); the observer reads it through a cell of the branch's own.
      // The branch read the event's triggered state from the value, which
      // records no watch; the observer wakes when the event is triggered.
      auto readsTriggered = [&] {
        WalkResult walked = expression->walk([&](semantic::SVCallExpressionOp
                                                     call) {
          SmallVector<Operation *> operands = getChildren(call);
          // A cast of the key names the same event (6.24.1), as do the
          // selected expression of a min:typ:max (11.11) and an assignment
          // of it (11.3.6, 6.17).
          Operation *operand = operands.size() == 1 ? operands[0] : nullptr;
          while (isa_and_nonnull<semantic::SVConversionExpressionOp,
                                 semantic::SVMinTypMaxExpressionOp,
                                 semantic::SVAssignmentExpressionOp>(operand)) {
            SmallVector<Operation *> inner = getChildren(operand);
            uint64_t index = inner.size();
            if (isa<semantic::SVConversionExpressionOp>(operand)) {
              index = inner.size() == 1 ? 0 : inner.size();
            } else if (auto assignment =
                           dyn_cast<semantic::SVAssignmentExpressionOp>(
                               operand)) {
              if (!assignment.getHasTimingControl() &&
                  !assignment.getOperatorKind() && inner.size() == 2)
                index = 1;
            } else if (auto selected = operand->getAttrOfType<IntegerAttr>(
                           "selected_index");
                       selected && !selected.getValue().isNegative()) {
              index = selected.getValue().getLimitedValue();
            }
            operand = index < inner.size() ? inner[index] : nullptr;
          }
          auto named =
              dyn_cast_or_null<semantic::SVNamedValueExpressionOp>(operand);
          return call.getIsSystemCall() &&
                         call.getCalleeName() == "triggered" && named &&
                         named.getReferencedPath() == key
                     ? WalkResult::interrupt()
                     : WalkResult::advance();
        });
        return walked.wasInterrupted();
      };
      if (isa<sim::EventType>((*value).getType()) && readsTriggered())
        dependencies.push_back(sim::SimManagedWatchOp::create(
            builder, location, sim::ManagedWatchType::get(builder.getContext()),
            *value, sim::ManagedWatchKind::Event));
      value = sim::SimRefAllocOp::create(builder, location, cell, *value)
                  .getResult();
    }
    captures.push_back(*value);
  }
  if (includeStaticDependencies) {
    // Narrow whole-struct/array real-bearing dependencies to the exact static
    // sub-views read by the event expression so a write to an unrelated
    // sibling cannot trigger a spurious NaN re-evaluation (IEEE 1800-2023
    // 6.12, 9.4.2).
    auto appendStaticDependency = [&](StringRef pathName, Value watched) {
      auto pushUnique = [&](Value dep) {
        if (!llvm::is_contained(dependencies, dep))
          dependencies.push_back(dep);
      };
      if (!narrowStaticDependencies) {
        pushUnique(watched);
        return;
      }
      auto refType = dyn_cast<sim::RefType>(watched.getType());
      auto arg = dyn_cast<BlockArgument>(watched);
      if (!refType || !arg || arg.getOwner() != &function.getBody().front()) {
        pushUnique(watched);
        return;
      }
      Type stored = refType.getElementType();
      if (!isa<sim::UnpackedStructType, sim::UnpackedArrayType>(stored) ||
          !sim::containsRealType(stored)) {
        pushUnique(watched);
        return;
      }
      std::optional<uint64_t> span = sim::getProvenanceSpan(stored);
      if (!span || *span == 0) {
        pushUnique(watched);
        return;
      }
      Operation *root = getObserverReads(expression).root;
      ReferenceWindows readWindows;
      bool bail = false;
      root->walk([&](Operation *nested) {
        if (bail)
          return WalkResult::interrupt();
        if (auto call = dyn_cast<semantic::SVCallExpressionOp>(nested)) {
          if (!call.getIsSystemCall()) {
            bail = true;
            return WalkResult::interrupt();
          }
          return WalkResult::advance();
        }
        auto refPath = nested->getAttrOfType<StringAttr>("referenced_path");
        if (!refPath || refPath.getValue() != pathName)
          return WalkResult::advance();
        if (!isa<semantic::SVNamedValueExpressionOp,
                 semantic::SVHierarchicalValueExpressionOp>(nested)) {
          bail = true;
          return WalkResult::interrupt();
        }
        auto best = getStaticReadWindow(nested);
        if (!best || best->reference != watched) {
          bail = true;
          return WalkResult::interrupt();
        }
        Operation *cur = nested;
        while (cur != root) {
          Operation *parent = cur->getParentOp();
          if (!parent ||
              !isa<semantic::SVMemberAccessExpressionOp,
                   semantic::SVElementSelectExpressionOp,
                   semantic::SVRangeSelectExpressionOp>(parent))
            break;
          auto parentChildren = getChildren(parent);
          if (parentChildren.empty() || parentChildren.front() != cur)
            break;
          if (isa<semantic::SVMemberAccessExpressionOp>(parent)) {
            auto curType = queryNormalizedSemanticType(cur);
            if (failed(curType) ||
                isa<sim::PackedUnionType, sim::UnpackedUnionType>(*curType))
              break;
          }
          auto parentWindow = getStaticReadWindow(parent);
          if (!parentWindow || parentWindow->reference != watched)
            break;
          best = parentWindow;
          cur = parent;
        }
        readWindows.push_back({best->offset, best->width});
        return WalkResult::advance();
      });
      if (bail || readWindows.empty()) {
        pushUnique(watched);
        return;
      }
      SmallVector<std::pair<uint64_t, uint64_t>> spans;
      for (auto [offset, width] : readWindows) {
        if (width == 0 || offset >= *span)
          continue;
        uint64_t end = width >= *span - offset ? *span : offset + width;
        spans.push_back({offset, end});
      }
      if (spans.empty()) {
        pushUnique(watched);
        return;
      }
      llvm::sort(spans);
      SmallVector<std::pair<uint64_t, uint64_t>> mergedSpans;
      for (auto [begin, end] : spans) {
        if (mergedSpans.empty() || begin > mergedSpans.back().second)
          mergedSpans.push_back({begin, end});
        else
          mergedSpans.back().second = std::max(mergedSpans.back().second, end);
      }
      if (mergedSpans.size() == 1 && mergedSpans.front().first == 0 &&
          mergedSpans.front().second == *span) {
        pushUnique(watched);
        return;
      }
      SmallVector<sim::StorageView> views;
      bool planned = true;
      for (auto [begin, end] : mergedSpans)
        planned = planned &&
                  sim::planStorageViews(stored, begin, end - begin,
                                        maxSensitivityViews, views);
      if (!planned || views.empty()) {
        pushUnique(watched);
        return;
      }
      OpBuilder entry = OpBuilder::atBlockBegin(&function.getBody().front());
      for (const sim::StorageView &view : views)
        pushUnique(sim::createStorageView(entry, location, watched, view));
    };
    for (Attribute path : dependencyPaths) {
      FailureOr<Value> value = resolve(path);
      if (failed(value))
        return failure();
      if (!isa<sim::RefType, sim::ArgumentRefType, sim::NetType,
               sim::EventType>((*value).getType())) {
        emitError(location) << "observer dependency is not a watchable handle: "
                            << (*value).getType();
        return failure();
      }
      appendStaticDependency(cast<StringAttr>(path).getValue(), *value);
    }
  }
  // IEEE 1800-2023 25.9: a member read through a virtual interface selects
  // one interface instance's storage at a time, which no captured path names.
  // Watch every storage it can select, so the evaluator runs again when the
  // selected one changes; it also runs when the interface handle changes. So
  // does a subroutine the expression calls (9.4.2).
  if (includeStaticDependencies) {
    Operation *root = getObserverReads(expression).root;
    WalkResult walked = root->walk<WalkOrder::PreOrder>([&](Operation *nested) {
      if (isConstantSizeQueryCall(nested))
        return WalkResult::skip();
      if (isa<semantic::SVCallExpressionOp>(nested)) {
        if (auto keys =
                sim::get<sim::metadata::CalleeVirtualInterfaceReads>(nested))
          for (Attribute key : keys)
            forEachVirtualInterfaceInstanceMember(
                key, location, [&](Value target) {
                  if (!llvm::is_contained(dependencies, target))
                    dependencies.push_back(target);
                });
        return WalkResult::advance();
      }
      auto member = dyn_cast<semantic::SVMemberAccessExpressionOp>(nested);
      if (!member)
        return WalkResult::advance();
      FailureOr<SmallVector<Value>> targets =
          getVirtualInterfaceReadTargets(member);
      if (failed(targets))
        return WalkResult::interrupt();
      for (Value target : *targets)
        if (!llvm::is_contained(dependencies, target))
          dependencies.push_back(target);
      return WalkResult::advance();
    });
    if (walked.wasInterrupted())
      return failure();
  }
  for (Value dependency : dynamicDependencies) {
    if (!isa<sim::EventType, sim::ManagedWatchType>(dependency.getType())) {
      emitError(location)
          << "dynamic observer dependency is not a named-event or "
             "managed-watch handle: "
          << dependency.getType();
      return failure();
    }
    if (!llvm::is_contained(dependencies, dependency))
      dependencies.push_back(dependency);
  }
  Type resultType;
  if (*parsedResult == ObserverResult::Truth ||
      *parsedResult == ObserverResult::Event ||
      *parsedResult == ObserverResult::Differs ||
      *parsedResult == ObserverResult::Flips) {
    resultType = builder.getI1Type();
  } else if (auto coerced =
                 sim::get<sim::metadata::ObserverCoercedType>(expression)) {
    resultType = coerced.getValue();
  } else {
    FailureOr<Type> normalized = getNormalizedSemanticType(expression);
    if (failed(normalized))
      return failure();
    resultType = isa<FloatType>(*normalized)
                     ? *normalized
                     : sim::getPackedScalarType(*normalized);
    if (!resultType) {
      emitError(location)
          << "observer expression does not have a packed scalar result";
      return failure();
    }
  }
  SmallVector<Value> operands(captures);
  llvm::append_range(operands, dependencies);
  auto binding = sim::SimObserverBindOp::create(
      builder, location,
      sim::ObserverType::get(function.getContext(), resultType), evaluator,
      operands,
      builder.getI32IntegerAttr(static_cast<uint32_t>(captures.size())));
  if (*parsedResult == ObserverResult::Event)
    ::talos::schedule::set<observerEventPrimaryAttrName>(binding,
                                                         builder.getUnitAttr());
  return binding.getResult();
}

bool UnitLowering::observesDifference(Operation *expression) {
  auto kind = sim::get<sim::metadata::ObserverResult>(expression);
  std::optional<ObserverResult> result = parseObserverResult(kind);
  return result == ObserverResult::Differs || result == ObserverResult::Flips;
}

LogicalResult UnitLowering::evaluateMonitorArguments(
    ArrayRef<Operation *> arguments,
    llvm::SmallPtrSetImpl<Operation *> &managed) {
  auto observed = llvm::make_filter_range(arguments, [](Operation *argument) {
    return sim::has<sim::metadata::Observer>(argument);
  });
  if (observed.empty())
    return success();
  Location location = getSemanticLocation(*observed.begin());
  Block *display = nullptr;
  if (sim::has<sim::metadata::ObserverKeepsValue>(*observed.begin())) {
    for (Operation *argument : observed) {
      FailureOr<Type> type = getNormalizedSemanticType(argument);
      if (showsStrength(argument)) {
        type = sim::StringType::get(function.getContext());
        // The strength can change alone (21.2.1.4), and nothing announces that.
        // The end of each step looks for it without evaluating the selectors.
        for (Operation *selector : getEffectfulSelectors(argument)) {
          FailureOr<Type> selectorType = getNormalizedSemanticType(selector);
          if (failed(selectorType) ||
              failed(allocateMonitorValue(selector, *selectorType)))
            return failure();
        }
      }
      if (failed(type) || failed(allocateMonitorValue(argument, *type)))
        return failure();
    }
    // The first display and that of $monitoron evaluate the arguments here. Any
    // other one follows a comparison, which did.
    display = branchIfSampled(location);
  }
  for (Operation *argument : observed) {
    // Start a separate group of managed reads for each argument that needs one.
    Location argumentLocation = getSemanticLocation(argument);
    auto begin = sim::SimObserverReadsBeginOp::create(builder, argumentLocation,
                                                      function.getArgument(0));
    llvm::SetVector<Value> reads;
    FailureOr<Value> value;
    {
      llvm::SaveAndRestore recording(observedDependencies, &reads);
      value = showsStrength(argument) ? lowerStrengthText(argument)
                                      : lowerExpression(argument);
    }
    if (failed(value))
      return failure();
    bool reports = callsReportingSubroutine(argument);
    for (Value read : reads)
      if (read.getDefiningOp<sim::SimManagedWatchOp>()) {
        OpBuilder::InsertionGuard guard(builder);
        builder.setInsertionPointAfterValue(read);
        sim::SimObserverManagedReadOp::create(builder, read.getLoc(),
                                              function.getArgument(0), read);
        reports = true;
      }
    if (reports)
      managed.insert(argument);
    else
      begin.erase();
    if (display)
      keepMonitorValue(argument, *value);
    else
      monitorValues[argument] = *value;
  }
  if (display) {
    cf::BranchOp::create(builder, location, display);
    setCurrent(display);
  }
  for (Operation *argument : observed)
    expressionCaptures[argument] = lowerMonitorValue(argument);
  return success();
}

LogicalResult UnitLowering::allocateMonitorValue(Operation *expression,
                                                 Type type) {
  // The variable outlives every wait of the monitor. Its type keeps managed
  // values reachable until the display has used them.
  Location location = getSemanticLocation(expression);
  OpBuilder entry = OpBuilder::atBlockBegin(&function.getBody().front());
  Value initial = createDefaultValue(entry, location, type);
  if (!initial)
    return emitError(location)
               << "$monitor doesn't support an argument of this type",
           failure();
  keptValues[expression] = sim::SimRefAllocOp::create(
      entry, location, sim::RefType::get(entry.getContext(), type), initial);
  return success();
}

void UnitLowering::keepMonitorValue(Operation *expression, Value value) {
  Location location = getSemanticLocation(expression);
  Value copy = cloneSequentialValue(value, location);
  sim::SimRefStoreOp::create(builder, location, copy,
                             keptValues.lookup(expression));
}

Block *UnitLowering::branchIfSampled(Location location) {
  Value sampled =
      sim::SimMonitorSampledOp::create(builder, location, builder.getI1Type());
  Block *evaluate = addBlock(), *other = addBlock();
  cf::CondBranchOp::create(builder, location, sampled, other, evaluate);
  setCurrent(evaluate);
  return other;
}

void UnitLowering::addKeptValues(Operation *argument,
                                 llvm::StringMap<Value> &captures) {
  Value cell = keptValues.lookup(argument);
  if (!cell)
    return;
  captures[latestValuePath] = cell;
  if (showsStrength(argument))
    for (auto [ordinal, selector] :
         llvm::enumerate(getEffectfulSelectors(argument)))
      captures[getKeptSelectorPath(ordinal)] = keptValues.lookup(selector);
}

Value UnitLowering::lowerMonitorValue(Operation *argument) {
  if (Value cell = keptValues.lookup(argument))
    return sim::SimRefLoadOp::create(
        builder, getSemanticLocation(argument),
        cast<sim::RefType>(cell.getType()).getElementType(), cell);
  return monitorValues.lookup(argument);
}

bool UnitLowering::showsStrength(Operation *expression) {
  auto type = sim::get<sim::metadata::ObserverCoercedType>(expression);
  return type && isa<sim::StringType>(type.getValue()) &&
         observesDifference(expression);
}

FailureOr<Value> UnitLowering::lowerStrengthText(Operation *expression) {
  auto items = lowerOutputListItems(
      expression, /*interpretLiteralsAsFormats=*/true, std::nullopt, {'v'});
  if (failed(items))
    return failure();
  Location location = getSemanticLocation(expression);
  Value format = sim::SimBytesConstantOp::create(builder, location, "%v");
  items->items.insert(items->items.begin(), format);
  items->flags.insert(items->flags.begin(),
                      TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT);
  return sim::SimStringOutputFormatOp::create(
             builder, location, sim::StringType::get(function.getContext()),
             function.getArgument(0), items->items, sim::Radix::Decimal,
             items->flags, getUnitDisplayScope(), StringAttr{},
             sim::get<sim::metadata::DelayScale>(function),
             designTimePrecisionExponent())
      .getResult();
}

bool UnitLowering::observesFlips(Operation *expression) {
  return parseObserverResult(sim::get<sim::metadata::ObserverResult>(
             expression)) == ObserverResult::Flips;
}

FailureOr<Value>
UnitLowering::bindDifferenceObserver(Operation *expression, Value current,
                                     ValueRange dynamicDependencies,
                                     Location location) {
  llvm::StringMap<Value> compared;
  if (observesFlips(expression)) {
    MLIRContext *context = builder.getContext();
    Type bitType = builder.getI1Type();
    Value bit = arith::ConstantOp::create(builder, location, bitType,
                                          builder.getBoolAttr(false));
    compared[latestValuePath] = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(context, current.getType()),
        cloneSequentialValue(current, location));
    compared[flippedBitPath] = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(context, bitType), bit);
  } else if (getDisplayedValueType(current.getType()) != current.getType()) {
    FailureOr<Value> box = boxValue(current, location);
    if (failed(box))
      return failure();
    compared[displayedValuePath] = *box;
  } else {
    compared[displayedValuePath] = cloneSequentialValue(current, location);
  }
  addKeptValues(expression, compared);
  return bindObserver(expression, dynamicDependencies,
                      /*includeStaticDependencies=*/true, &compared);
}

//===----------------------------------------------------------------------===//
// Normalized value conversions
//===----------------------------------------------------------------------===//

LLVM_ATTRIBUTE_NOINLINE FailureOr<Value>
UnitLowering::convertContainerBitstream(Value value, Type targetType,
                                        Type targetScalar, Type sourceElement,
                                        Location location) {
  Type elementScalar = sim::getPackedScalarType(sourceElement);
  std::optional<unsigned> targetWidth =
      targetScalar ? sim::getPackedWidth(targetScalar) : std::nullopt;
  std::optional<unsigned> elementWidth =
      elementScalar ? sim::getPackedWidth(elementScalar) : std::nullopt;
  if (!targetWidth || *targetWidth == 0 || !elementScalar || !elementWidth ||
      *elementWidth == 0)
    return emitError(location) << "unsupported bit-stream cast from "
                               << value.getType() << " to " << targetType,
           failure();
  // IEEE 1800-2023 6.24.3: sequential-container ordinal zero or the first
  // index-sorted associative value occupies the most-significant bits. Unlike
  // an ordinary integral conversion or streaming assignment, a bit-stream
  // cast requires the source and destination widths to match exactly.
  if (*targetWidth % *elementWidth != 0)
    return emitError(location)
               << "bit-stream cast source element width does not divide "
                  "the packed target width",
           failure();
  uint64_t expectedCount = *targetWidth / *elementWidth;
  auto i64Constant = [&](uint64_t constant) -> Value {
    return arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                     builder.getI64IntegerAttr(constant));
  };
  recordContainerSizeRead(value, location);
  Value count = sim::SimContainerSizeOp::create(builder, location,
                                                builder.getI64Type(), value);
  Value matches =
      arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq, count,
                            i64Constant(expectedCount));
  Block *accepted = addBlock();
  Block *rejected = addBlock();
  cf::CondBranchOp::create(builder, location, matches, accepted, ValueRange{},
                           rejected, ValueRange{});
  setCurrent(rejected);
  if (failed(emitRuntimeFatal(
          location, "bit-stream cast source and destination widths differ")))
    return failure();
  setCurrent(accepted);
  Value packed = sim::SimContainerExportBitstreamOp::create(
      builder, location, targetScalar, value);
  if (targetScalar == targetType)
    return packed;
  return sim::SimPackedUnflattenOp::create(builder, location, targetType,
                                           packed)
      .getResult();
}

FailureOr<Value> UnitLowering::lowerComparedBits(Value value, Type bits,
                                                 Location location) {
  if (sim::getDenseAggregateBitsType(value.getType()) == bits)
    return sim::SimAggregateBitsOp::create(builder, location, bits, value)
        .getResult();
  return convertFixedAggregateBitstream(value, bits, bits, location);
}

LLVM_ATTRIBUTE_NOINLINE FailureOr<Value>
UnitLowering::convertFixedAggregateBitstream(Value value, Type targetType,
                                             Type targetScalar,
                                             Location location) {
  std::optional<SmallVector<uint64_t>> plan =
      sim::getFixedBitStreamPlan(value.getType());
  std::optional<unsigned> targetWidth = sim::getPackedWidth(targetScalar);
  if (!plan || !targetWidth)
    return emitError(location) << "unsupported fixed aggregate bit-stream "
                                  "cast from "
                               << value.getType() << " to " << targetType,
           failure();
  uint64_t sourceWidth = (*plan)[3];
  if (sourceWidth != *targetWidth)
    return emitError(location)
               << "bit-stream cast source and destination widths differ ("
               << sourceWidth << " vs " << *targetWidth << ")",
           failure();
  SmallVector<int64_t> encoded;
  encoded.reserve(plan->size());
  llvm::transform(*plan, std::back_inserter(encoded),
                  [](uint64_t word) { return static_cast<int64_t>(word); });
  Value packed = sim::SimAggregateExportBitstreamOp::create(
      builder, location, targetScalar, value,
      builder.getDenseI64ArrayAttr(encoded));
  if (targetScalar == targetType)
    return packed;
  return sim::SimPackedUnflattenOp::create(builder, location, targetType,
                                           packed)
      .getResult();
}

LLVM_ATTRIBUTE_NOINLINE FailureOr<Value>
UnitLowering::convertRecursiveBitstream(Value value, Type targetType,
                                        Type targetScalar, Location location,
                                        bool allowHiddenRoot) {
  std::optional<SmallVector<uint64_t>> plan = sim::getRecursiveBitStreamPlan(
      value.getType(), [&](sim::ClassHandleType handle, bool directRoot) {
        return std::optional<uint64_t>(sim::getClassBitStreamGroupID(
            handle, allowHiddenRoot && directRoot));
      });
  if (!plan)
    return emitError(location) << "unsupported recursively dynamic bit-stream "
                                  "cast from "
                               << value.getType() << " to " << targetType,
           failure();
  bool observe = observedDependencies != nullptr;
  SmallVector<int64_t> encoded;
  encoded.reserve(plan->size());
  llvm::transform(*plan, std::back_inserter(encoded),
                  [](uint64_t word) { return static_cast<int64_t>(word); });
  auto packed = sim::SimRecursiveExportBitstreamOp::create(
      builder, location,
      TypeRange{targetScalar, builder.getI1Type(),
                sim::ManagedWatchType::get(function.getContext())},
      value, builder.getDenseI64ArrayAttr(encoded),
      observe ? builder.getUnitAttr() : UnitAttr{},
      allowHiddenRoot ? builder.getUnitAttr() : UnitAttr{}, IntegerAttr{});
  if (observe)
    recordSensitivity(packed.getWatch());
  Block *accepted = addBlock();
  Block *rejected = addBlock();
  cf::CondBranchOp::create(builder, location, packed.getMatched(), accepted,
                           ValueRange{}, rejected, ValueRange{});
  setCurrent(rejected);
  if (failed(emitRuntimeFatal(
          location, "bit-stream cast source and destination widths differ")))
    return failure();
  setCurrent(accepted);
  if (targetScalar == targetType)
    return packed.getResult();
  return sim::SimPackedUnflattenOp::create(builder, location, targetType,
                                           packed.getResult())
      .getResult();
}

LLVM_ATTRIBUTE_NOINLINE FailureOr<Value>
UnitLowering::convertStringBitstream(Value value, Type targetType,
                                     Type targetScalar, Location location) {
  std::optional<unsigned> targetWidth = sim::getPackedWidth(targetScalar);
  if (!targetWidth || *targetWidth == 0 || (*targetWidth % 8) != 0)
    return emitError(location)
               << "string bit-stream cast destination width must be a "
                  "nonzero multiple of eight bits",
           failure();

  Type bitsType = IntegerType::get(value.getContext(), *targetWidth);
  auto toPacked = sim::SimStringToPackedExactOp::create(
      builder, location, TypeRange{bitsType, builder.getI1Type()}, value);
  Block *accepted = addBlock();
  Block *rejected = addBlock();
  cf::CondBranchOp::create(builder, location, toPacked.getMatched(), accepted,
                           ValueRange{}, rejected, ValueRange{});
  setCurrent(rejected);
  if (failed(emitRuntimeFatal(
          location, "bit-stream cast source and destination widths differ")))
    return failure();
  setCurrent(accepted);
  Value bits = toPacked.getResult();
  Value packed = bits;
  if (isa<sim::LogicType>(targetScalar))
    packed =
        sim::SimLogicFromBitsOp::create(builder, location, targetScalar, bits);
  if (targetScalar == targetType)
    return packed;
  return sim::SimPackedUnflattenOp::create(builder, location, targetType,
                                           packed)
      .getResult();
}

LLVM_ATTRIBUTE_NOINLINE FailureOr<Value>
UnitLowering::convertExplicitBitstreamToPacked(Value value, Type targetScalar,
                                               Location location,
                                               bool allowHiddenRoot) {
  std::optional<unsigned> targetWidth = sim::getPackedWidth(targetScalar);
  if (!targetWidth || *targetWidth == 0)
    return emitError(location)
               << "bit-stream target width is not representable",
           failure();
  if (Type sourceScalar = sim::getPackedScalarType(value.getType())) {
    std::optional<unsigned> sourceWidth = sim::getPackedWidth(sourceScalar);
    if (!sourceWidth || *sourceWidth != *targetWidth)
      return emitError(location)
                 << "bit-stream cast source and destination widths differ",
             failure();
    FailureOr<Value> packed = toPackedScalar(value, location);
    if (failed(packed))
      return failure();
    return convert(*packed, targetScalar, false, location);
  }
  if (isa<sim::StringType>(value.getType()))
    return convertStringBitstream(value, targetScalar, targetScalar, location);
  Type containerElement;
  if (auto array = dyn_cast<sim::DynamicArrayType>(value.getType()))
    containerElement = array.getElementType();
  else if (auto queue = dyn_cast<sim::QueueType>(value.getType()))
    containerElement = queue.getElementType();
  else if (auto associative = dyn_cast<sim::AssocArrayType>(value.getType()))
    containerElement = associative.getElementType();
  if (containerElement) {
    if (sim::getPackedScalarType(containerElement))
      return convertContainerBitstream(value, targetScalar, targetScalar,
                                       containerElement, location);
    return convertRecursiveBitstream(value, targetScalar, targetScalar,
                                     location);
  }
  if (isa<sim::ClassHandleType>(value.getType()))
    return convertRecursiveBitstream(value, targetScalar, targetScalar,
                                     location, allowHiddenRoot);
  if (isa<sim::UnpackedArrayType, sim::UnpackedStructType>(value.getType())) {
    if (sim::getFixedBitStreamPlan(value.getType()))
      return convertFixedAggregateBitstream(value, targetScalar, targetScalar,
                                            location);
    return convertRecursiveBitstream(value, targetScalar, targetScalar,
                                     location, allowHiddenRoot);
  }
  return emitError(location) << "unsupported bit-stream cast from "
                             << value.getType() << " to " << targetScalar,
         failure();
}

LLVM_ATTRIBUTE_NOINLINE FailureOr<Value>
UnitLowering::convertFixedBitstreamTarget(Value value, Type targetType,
                                          Location location,
                                          bool allowHiddenRoot,
                                          bool dpiLayout) {
  std::optional<SmallVector<uint64_t>> plan =
      dpiLayout ? sim::getDPIAggregateBitStreamImportPlan(targetType)
                : sim::getFixedBitStreamImportPlan(targetType);
  if (!plan)
    return failure();
  uint64_t width = (*plan)[3];
  if (width == 0 || width > std::numeric_limits<unsigned>::max())
    return emitError(location)
               << "fixed bit-stream target width is not representable",
           failure();
  Type scalar = streamContainsFourState(value.getType())
                    ? Type(sim::LogicType::get(function.getContext(), width))
                    : Type(IntegerType::get(function.getContext(), width));
  FailureOr<Value> packed = convertExplicitBitstreamToPacked(
      value, scalar, location, allowHiddenRoot);
  if (failed(packed))
    return failure();
  SmallVector<int64_t> encoded;
  encoded.reserve(plan->size());
  llvm::transform(*plan, std::back_inserter(encoded),
                  [](uint64_t word) { return static_cast<int64_t>(word); });
  return sim::SimAggregateImportBitstreamOp::create(
             builder, location, targetType, *packed,
             builder.getDenseI64ArrayAttr(encoded))
      .getResult();
}

namespace {

struct BitStreamTargetShape {
  uint64_t fixedWidth = 0;
  uint64_t unboundedLeaves = 0;
};

static std::optional<BitStreamTargetShape> getBitStreamTargetShape(Type type) {
  if (Type scalar = sim::getPackedScalarType(type)) {
    std::optional<unsigned> width = sim::getPackedWidth(scalar);
    if (!width || *width == 0)
      return std::nullopt;
    return BitStreamTargetShape{*width, 0};
  }
  if (isa<sim::StringType>(type))
    return BitStreamTargetShape{0, 1};
  if (auto array = dyn_cast<sim::DynamicArrayType>(type)) {
    std::optional<uint64_t> element =
        fixedBitStreamWidth(array.getElementType());
    if (!element || *element == 0)
      return std::nullopt;
    return BitStreamTargetShape{0, 1};
  }
  if (auto queue = dyn_cast<sim::QueueType>(type)) {
    std::optional<uint64_t> element =
        fixedBitStreamWidth(queue.getElementType());
    if (!element || *element == 0)
      return std::nullopt;
    return BitStreamTargetShape{0, 1};
  }
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type))
    return std::nullopt;
  BitStreamTargetShape result;
  unsigned count = sim::getAggregateNumElements(type);
  if (count == 0)
    return std::nullopt;
  for (unsigned ordinal = 0; ordinal < count; ++ordinal) {
    std::optional<BitStreamTargetShape> element =
        getBitStreamTargetShape(sim::getAggregateElementType(type, ordinal));
    if (!element ||
        element->fixedWidth >
            std::numeric_limits<uint64_t>::max() - result.fixedWidth ||
        element->unboundedLeaves >
            std::numeric_limits<uint64_t>::max() - result.unboundedLeaves)
      return std::nullopt;
    result.fixedWidth += element->fixedWidth;
    result.unboundedLeaves += element->unboundedLeaves;
  }
  return result;
}

} // namespace

LLVM_ATTRIBUTE_NOINLINE FailureOr<Value>
UnitLowering::materializeCompositeBitStreamTarget(Value stream,
                                                  Value totalWidth,
                                                  Type targetType,
                                                  Location location,
                                                  Value packedSource) {
  std::optional<BitStreamTargetShape> shape =
      getBitStreamTargetShape(targetType);
  if (!shape || shape->unboundedLeaves == 0)
    return failure();
  if (shape->fixedWidth > std::numeric_limits<unsigned>::max())
    return emitError(location)
               << "bit-stream target fixed width is not representable",
           failure();
  std::optional<unsigned> packedWidth =
      packedSource ? sim::getPackedWidth(packedSource.getType()) : std::nullopt;
  if (packedSource && (!packedWidth || *packedWidth == 0))
    return emitError(location) << "internal packed bit stream is invalid",
           failure();

  auto i64Constant = [&](uint64_t value) -> Value {
    return arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                     builder.getI64IntegerAttr(value));
  };
  Value zero = i64Constant(0);
  Value enough =
      arith::CmpIOp::create(builder, location, arith::CmpIPredicate::uge,
                            totalWidth, i64Constant(shape->fixedWidth));
  Block *accepted = addBlock();
  Block *rejected = addBlock();
  cf::CondBranchOp::create(builder, location, enough, accepted, ValueRange{},
                           rejected, ValueRange{});
  setCurrent(rejected);
  if (failed(emitRuntimeFatal(
          location, "bit-stream cast source and destination widths differ")))
    return failure();
  setCurrent(accepted);

  Value cursor = zero;
  uint64_t remainingFixed = shape->fixedWidth;
  bool usedGreedy = false;
  std::function<FailureOr<Value>(Type)> materialize;
  materialize = [&](Type type) -> FailureOr<Value> {
    std::optional<BitStreamTargetShape> local = getBitStreamTargetShape(type);
    if (!local)
      return failure();

    // A wholly fixed aggregate is one window and one compact import, even if
    // it contains millions of repeated leaves.
    if (local->unboundedLeaves == 0 &&
        isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type)) {
      std::optional<SmallVector<uint64_t>> plan =
          sim::getFixedBitStreamImportPlan(type);
      if (!plan || local->fixedWidth > remainingFixed ||
          local->fixedWidth > std::numeric_limits<unsigned>::max())
        return failure();
      remainingFixed -= local->fixedWidth;
      Type windowType =
          streamContainsFourState(packedSource ? packedSource.getType()
                                               : stream.getType())
              ? Type(sim::LogicType::get(function.getContext(),
                                         local->fixedWidth))
              : Type(
                    IntegerType::get(function.getContext(), local->fixedWidth));
      Value window;
      if (packedSource) {
        Value low = arith::SubIOp::create(
            builder, location,
            arith::SubIOp::create(builder, location, i64Constant(*packedWidth),
                                  cursor),
            i64Constant(local->fixedWidth));
        window = isa<sim::LogicType>(packedSource.getType())
                     ? Value(sim::SimLogicDynExtractOp::create(
                           builder, location, windowType, packedSource, low))
                     : Value(sim::SimBitsDynExtractOp::create(
                           builder, location, windowType, packedSource, low));
      } else {
        FailureOr<Value> read =
            readBitStreamValue(stream, cursor, windowType, location);
        if (failed(read))
          return failure();
        window = *read;
      }
      cursor = arith::AddIOp::create(builder, location, cursor,
                                     i64Constant(local->fixedWidth));
      SmallVector<int64_t> encoded;
      encoded.reserve(plan->size());
      llvm::transform(*plan, std::back_inserter(encoded),
                      [](uint64_t word) { return static_cast<int64_t>(word); });
      return sim::SimAggregateImportBitstreamOp::create(
                 builder, location, type, window,
                 builder.getDenseI64ArrayAttr(encoded))
          .getResult();
    }

    if (Type scalar = sim::getPackedScalarType(type)) {
      unsigned width = *sim::getPackedWidth(scalar);
      if (width > remainingFixed)
        return failure();
      remainingFixed -= width;
      Value value;
      if (packedSource) {
        Value low = arith::SubIOp::create(
            builder, location,
            arith::SubIOp::create(builder, location, i64Constant(*packedWidth),
                                  cursor),
            i64Constant(width));
        Type windowType =
            isa<sim::LogicType>(packedSource.getType())
                ? Type(sim::LogicType::get(function.getContext(), width))
                : Type(IntegerType::get(function.getContext(), width));
        value = isa<sim::LogicType>(packedSource.getType())
                    ? Value(sim::SimLogicDynExtractOp::create(
                          builder, location, windowType, packedSource, low))
                    : Value(sim::SimBitsDynExtractOp::create(
                          builder, location, windowType, packedSource, low));
        FailureOr<Value> converted = convert(value, scalar, false, location);
        if (failed(converted))
          return failure();
        value = *converted;
        if (scalar != type)
          value =
              sim::SimPackedUnflattenOp::create(builder, location, type, value);
      } else {
        FailureOr<Value> read =
            readBitStreamValue(stream, cursor, type, location);
        if (failed(read))
          return failure();
        value = *read;
      }
      cursor =
          arith::AddIOp::create(builder, location, cursor, i64Constant(width));
      return value;
    }

    if (isa<sim::StringType, sim::DynamicArrayType, sim::QueueType>(type)) {
      Value width = zero;
      if (!usedGreedy) {
        width = arith::SubIOp::create(
            builder, location,
            arith::SubIOp::create(builder, location, totalWidth, cursor),
            i64Constant(remainingFixed));
        Type elementType =
            isa<sim::StringType>(type) ? Type(builder.getI8Type())
            : isa<sim::DynamicArrayType>(type)
                ? cast<sim::DynamicArrayType>(type).getElementType()
                : cast<sim::QueueType>(type).getElementType();
        uint64_t elementWidth = *fixedBitStreamWidth(elementType);
        Value residue = arith::RemUIOp::create(builder, location, width,
                                               i64Constant(elementWidth));
        Value divisible = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, residue, zero);
        Block *divisibleBlock = addBlock();
        Block *invalidBlock = addBlock();
        cf::CondBranchOp::create(builder, location, divisible, divisibleBlock,
                                 ValueRange{}, invalidBlock, ValueRange{});
        setCurrent(invalidBlock);
        if (failed(emitRuntimeFatal(
                location,
                "bit-stream cast source has a partial target element")))
          return failure();
        setCurrent(divisibleBlock);
        usedGreedy = true;
      }
      FailureOr<Value> result = materializeDynamicBitStreamTarget(
          stream, width, type, location, packedSource, cursor);
      if (failed(result))
        return failure();
      cursor = arith::AddIOp::create(builder, location, cursor, width);
      return *result;
    }

    SmallVector<Value> elements;
    unsigned count = sim::getAggregateNumElements(type);
    elements.reserve(count);
    for (unsigned ordinal = 0; ordinal < count; ++ordinal) {
      FailureOr<Value> element =
          materialize(sim::getAggregateElementType(type, ordinal));
      if (failed(element))
        return failure();
      elements.push_back(*element);
    }
    return sim::SimAggregateConstructOp::create(builder, location, type,
                                                elements)
        .getResult();
  };

  FailureOr<Value> result = materialize(targetType);
  if (failed(result))
    return emitError(location)
               << "unsupported bit-stream cast target " << targetType,
           failure();
  return *result;
}

FailureOr<Value> UnitLowering::convert(Value value, Type targetType,
                                       bool sourceSigned, Location location,
                                       bool targetSigned) {
  if (value.getType() == targetType)
    return value;
  if (isa<sim::BoxType>(targetType)) {
    Type scalar = sim::getPackedScalarType(value.getType());
    if (!scalar || !sim::getPackedWidth(scalar).value_or(0))
      return emitError(location)
                 << "wildcard associative-array keys must be integral",
             failure();
    FailureOr<ContainerElementDescriptor> descriptor =
        describeContainerElement(value.getType(), location);
    if (failed(descriptor))
      return failure();
    // IEEE 1800-2023 7.8.1: a wildcard index is unsigned, so the box does not
    // record the sign of the index as written.
    Type arrayType =
        sim::DynamicArrayType::get(function.getContext(), value.getType());
    Value one = arith::ConstantIntOp::create(builder, location, 1, 64);
    Value zero = arith::ConstantIntOp::create(builder, location, 0, 64);
    Value array = sim::SimContainerCreateOp::create(
        builder, location, arrayType, one, descriptor->typeID, descriptor->kind,
        descriptor->flags, descriptor->valueSize, descriptor->alignment,
        descriptor->bitWidth,
        builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
        builder.getDenseI32ArrayAttr(descriptor->traceKinds),
        sim::ContainerKind::DynamicArray, 0);
    sim::SimContainerWriteOp::create(builder, location, array, zero,
                                     cloneSequentialValue(value, location));
    return sim::SimBoxPackOp::create(builder, location, targetType, array)
        .getResult();
  }
  if (isa<sim::StringType>(targetType)) {
    FailureOr<Value> packed = toPackedScalar(value, location);
    if (failed(packed))
      return failure();
    return sim::SimStringFromPackedOp::create(builder, location, targetType,
                                              *packed)
        .getResult();
  }
  if (isa<sim::StringType>(value.getType())) {
    Type scalarType = sim::getPackedScalarType(targetType);
    std::optional<unsigned> width =
        scalarType ? sim::getPackedWidth(scalarType) : std::nullopt;
    if (!scalarType || !width) {
      emitError(location) << "cannot convert string to " << targetType;
      return failure();
    }
    Type bitsType = IntegerType::get(value.getContext(), *width);
    Value bits =
        sim::SimStringToPackedOp::create(builder, location, bitsType, value);
    Value scalar = bits;
    if (isa<sim::LogicType>(scalarType))
      scalar =
          sim::SimLogicFromBitsOp::create(builder, location, scalarType, bits);
    if (scalarType == targetType)
      return scalar;
    return sim::SimPackedUnflattenOp::create(builder, location, targetType,
                                             scalar)
        .getResult();
  }
  if (isa<sim::ClassHandleType>(value.getType()) &&
      isa<sim::SemaphoreType, sim::MailboxType>(targetType))
    return sim::SimClassBuiltinUpcastOp::create(builder, location, targetType,
                                                value)
        .getResult();
  if (isa<sim::ClassHandleType>(value.getType()) &&
      isa<sim::ClassHandleType>(targetType))
    return sim::SimClassCastOp::create(builder, location, targetType, value)
        .getResult();
  if (isa<sim::CovergroupHandleType>(value.getType()) &&
      isa<sim::CovergroupHandleType>(targetType))
    return sim::SimCovergroupCastOp::create(builder, location, targetType,
                                            value)
        .getResult();
  if (isa<sim::VirtualInterfaceType>(value.getType()) &&
      isa<sim::VirtualInterfaceType>(targetType)) {
    auto source = cast<sim::VirtualInterfaceType>(value.getType());
    auto target = cast<sim::VirtualInterfaceType>(targetType);
    if (source.getInterfaceName() != target.getInterfaceName()) {
      emitError(location)
          << "cannot convert between different virtual-interface "
             "specializations";
      return failure();
    }
    StringRef sourceModport = source.getModport().getValue();
    StringRef targetModport = target.getModport().getValue();
    if (!sourceModport.empty() && sourceModport != targetModport) {
      emitError(location)
          << "cannot remove or change a virtual-interface modport view";
      return failure();
    }
    return sim::SimVirtualInterfaceCastOp::create(builder, location, targetType,
                                                  value)
        .getResult();
  }
  if (isa<sim::DynamicArrayType, sim::QueueType>(targetType)) {
    // A bit-stream cast partitions a fixed packed source from its most-
    // significant end into the dynamically sized target's element type.
    // Materialize directly so a wide cast does not allocate and traverse an
    // intermediate one-bit queue.
    Type sourceScalar = sim::getPackedScalarType(value.getType());
    std::optional<unsigned> sourceWidth = sim::getPackedWidth(value.getType());
    if (sourceScalar && sourceWidth && *sourceWidth != 0) {
      FailureOr<Value> scalar = toPackedScalar(value, location);
      if (failed(scalar))
        return failure();
      Value totalWidth =
          arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                    builder.getI64IntegerAttr(*sourceWidth));
      return materializeDynamicBitStreamTarget(Value{}, totalWidth, targetType,
                                               location, *scalar);
    }
  }
  if (isa<sim::DynamicArrayType, sim::QueueType>(value.getType())) {
    Type sourceElement =
        isa<sim::DynamicArrayType>(value.getType())
            ? cast<sim::DynamicArrayType>(value.getType()).getElementType()
            : cast<sim::QueueType>(value.getType()).getElementType();
    if (isa<sim::DynamicArrayType, sim::QueueType>(targetType)) {
      Type targetElement =
          isa<sim::DynamicArrayType>(targetType)
              ? cast<sim::DynamicArrayType>(targetType).getElementType()
              : cast<sim::QueueType>(targetType).getElementType();
      FailureOr<ContainerElementDescriptor> descriptor =
          describeContainerElement(targetElement, location);
      if (failed(descriptor))
        return failure();
      Value size = sim::SimContainerSizeOp::create(builder, location,
                                                   builder.getI64Type(), value);
      sim::ContainerKind containerKind = isa<sim::DynamicArrayType>(targetType)
                                             ? sim::ContainerKind::DynamicArray
                                             : sim::ContainerKind::Queue;
      uint64_t bound = 0;
      if (auto queue = dyn_cast<sim::QueueType>(targetType))
        bound = queue.getBound() ? queue.getBound() : UINT64_MAX;
      Value copiedSize = size;
      if (auto queue = dyn_cast<sim::QueueType>(targetType);
          queue && queue.getBound()) {
        Value capacity = arith::ConstantOp::create(
            builder, location, builder.getI64Type(),
            builder.getI64IntegerAttr(static_cast<uint64_t>(queue.getBound()) +
                                      1));
        Value truncated = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ugt, size, capacity);
        copiedSize = arith::SelectOp::create(builder, location, truncated,
                                             capacity, size);
        Block *warn = addBlock();
        Block *ready = addBlock();
        cf::CondBranchOp::create(builder, location, truncated, warn,
                                 ValueRange{}, ready, ValueRange{});
        setCurrent(warn);
        emitRuntimeWarning(location,
                           "bounded queue assignment discarded elements");
        cf::BranchOp::create(builder, location, ready);
        setCurrent(ready);
      }
      Value allocationSize = containerKind == sim::ContainerKind::DynamicArray
                                 ? size
                                 : Value(arith::ConstantOp::create(
                                       builder, location, builder.getI64Type(),
                                       builder.getI64IntegerAttr(0)));
      Value result = sim::SimContainerCreateOp::create(
          builder, location, targetType, allocationSize, descriptor->typeID,
          descriptor->kind, descriptor->flags, descriptor->valueSize,
          descriptor->alignment, descriptor->bitWidth,
          builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
          builder.getDenseI32ArrayAttr(descriptor->traceKinds), containerKind,
          bound);
      Block *header = addBlock();
      header->addArgument(builder.getI64Type(), location);
      Block *body = addBlock();
      Block *exit = addBlock();
      Value zero =
          arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                    builder.getI64IntegerAttr(0));
      cf::BranchOp::create(builder, location, header, ValueRange{zero});
      setCurrent(header);
      Value index = header->getArgument(0);
      Value more = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ult, index, copiedSize);
      cf::CondBranchOp::create(builder, location, more, body, ValueRange{},
                               exit, ValueRange{});
      setCurrent(body);
      Value source = sim::SimContainerReadOp::create(
          builder, location, sourceElement, value, index);
      FailureOr<Value> converted =
          convert(source, targetElement, sourceSigned, location, targetSigned);
      if (failed(converted))
        return failure();
      sim::SimContainerWriteOp::create(builder, location, result, index,
                                       *converted);
      Value one =
          arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                    builder.getI64IntegerAttr(1));
      Value next = arith::AddIOp::create(builder, location, index, one);
      cf::BranchOp::create(builder, location, header, ValueRange{next});
      setCurrent(exit);
      return result;
    }
    if (Type targetScalar = sim::getPackedScalarType(targetType)) {
      return convertContainerBitstream(value, targetType, targetScalar,
                                       sourceElement, location);
    }
  }
  if (isa<FloatType>(value.getType()) && isa<FloatType>(targetType)) {
    auto source = cast<FloatType>(value.getType());
    auto target = cast<FloatType>(targetType);
    if (source.getWidth() < target.getWidth())
      return arith::ExtFOp::create(builder, location, target, value)
          .getResult();
    return arith::TruncFOp::create(builder, location, target, value)
        .getResult();
  }
  if (targetType.isF32()) {
    if (isa<IntegerType>(value.getType()))
      return sim::SimRealFromIntegerOp::create(builder, location, targetType,
                                               value, sourceSigned)
          .getResult();
    if (auto sourceLogic = dyn_cast<sim::LogicType>(value.getType())) {
      // IEEE 1800-2017 6.12.2 applies the same per-bit X/Z-to-zero rule to
      // shortreal as to real. Keep the conversion in Simulation IR so native
      // and bytecode tiers share the rounding semantics.
      Type bitsType =
          IntegerType::get(value.getContext(), sourceLogic.getWidth());
      Value bits =
          sim::SimLogicToBitsOp::create(builder, location, bitsType, value);
      return sim::SimRealFromIntegerOp::create(
                 builder, location, targetType, bits,
                 builder.getBoolAttr(sourceSigned))
          .getResult();
    }
  }
  if (targetType.isF64()) {
    if (auto sourceInt = dyn_cast<IntegerType>(value.getType()))
      return sim::SimRealFromIntegerOp::create(
                 builder, location, targetType, value,
                 builder.getBoolAttr(sourceSigned))
          .getResult();
    if (auto sourceLogic = dyn_cast<sim::LogicType>(value.getType())) {
      // IEEE 1800-2017 6.12.2: "Individual bits that are x or z in the net or
      // the variable shall be treated as zero upon conversion." That is
      // per-bit, not all-or-nothing, and it is exactly what logic.to_bits
      // already performs, so no separate normalization is needed.
      Type bitsType =
          IntegerType::get(value.getContext(), sourceLogic.getWidth());
      Value bits =
          sim::SimLogicToBitsOp::create(builder, location, bitsType, value);
      return sim::SimRealFromIntegerOp::create(
                 builder, location, targetType, bits,
                 builder.getBoolAttr(sourceSigned))
          .getResult();
    }
  }
  if (value.getType().isF64()) {
    if (auto targetInt = dyn_cast<IntegerType>(targetType))
      return sim::SimRealToIntegerOp::create(builder, location, targetInt,
                                             value,
                                             builder.getBoolAttr(targetSigned))
          .getResult();
    if (auto targetLogic = dyn_cast<sim::LogicType>(targetType)) {
      Type bitsType =
          IntegerType::get(value.getContext(), targetLogic.getWidth());
      Value bits =
          sim::SimRealToIntegerOp::create(builder, location, bitsType, value,
                                          builder.getBoolAttr(targetSigned));
      Value converted =
          sim::SimLogicFromBitsOp::create(builder, location, targetLogic, bits);

      // IEEE 1800 real-to-integral conversion produces an unknown value for
      // NaN and either infinity. A two-state destination subsequently coerces
      // that unknown to zero, but a four-state destination must retain it.
      // Inspect the IEEE-754 exponent here so the integer conversion itself
      // can remain the shared two-state primitive.
      Type i64 = builder.getI64Type();
      Value encoded = arith::BitcastOp::create(builder, location, i64, value);
      Value shift = arith::ConstantOp::create(builder, location, i64,
                                              builder.getI64IntegerAttr(52));
      Value exponent =
          arith::ShRUIOp::create(builder, location, encoded, shift);
      Value exponentMask = arith::ConstantOp::create(
          builder, location, i64, builder.getI64IntegerAttr(0x7ff));
      exponent =
          arith::AndIOp::create(builder, location, exponent, exponentMask);
      Value finite = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, exponent, exponentMask);
      Value unknown = createDefaultValue(builder, location, targetLogic);
      return arith::SelectOp::create(builder, location, finite, converted,
                                     unknown)
          .getResult();
    }
  }
  if (value.getType().isF32()) {
    Value wide =
        arith::ExtFOp::create(builder, location, builder.getF64Type(), value);
    return convert(wide, targetType, sourceSigned, location, targetSigned);
  }
  if (auto sourceArray = dyn_cast<sim::UnpackedArrayType>(value.getType())) {
    // IEEE 1800-2017 7.6: a fixed-size unpacked array is assignment compatible
    // with a dynamic array or queue of an equivalent element type, and 7.5.1
    // takes the same array as the initializer of a `new[]`. The elements move
    // in order, so the container is built at the source's own size.
    Type containerElement;
    if (auto dynamicTarget = dyn_cast<sim::DynamicArrayType>(targetType))
      containerElement = dynamicTarget.getElementType();
    else if (auto queueTarget = dyn_cast<sim::QueueType>(targetType))
      containerElement = queueTarget.getElementType();
    if (containerElement) {
      unsigned sourceCount = sim::getAggregateNumElements(sourceArray);
      FailureOr<ContainerElementDescriptor> descriptor =
          describeContainerElement(containerElement, location);
      if (failed(descriptor))
        return failure();
      auto queue = dyn_cast<sim::QueueType>(targetType);
      uint64_t bound = 0;
      if (queue)
        bound = queue.getBound() ? queue.getBound() : UINT64_MAX;
      unsigned copiedCount = sourceCount;
      if (queue && queue.getBound()) {
        uint64_t capacity = static_cast<uint64_t>(queue.getBound()) + 1;
        if (sourceCount > capacity) {
          emitRuntimeWarning(location,
                             "bounded queue assignment discarded elements");
          copiedCount = static_cast<unsigned>(capacity);
        }
      }
      Value size = arith::ConstantOp::create(
          builder, location, builder.getI64Type(),
          builder.getI64IntegerAttr(queue ? 0 : sourceCount));
      Value container = sim::SimContainerCreateOp::create(
          builder, location, targetType, size, descriptor->typeID,
          descriptor->kind, descriptor->flags, descriptor->valueSize,
          descriptor->alignment, descriptor->bitWidth,
          builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
          builder.getDenseI32ArrayAttr(descriptor->traceKinds),
          queue ? sim::ContainerKind::Queue : sim::ContainerKind::DynamicArray,
          bound);
      for (unsigned ordinal = 0; ordinal < copiedCount; ++ordinal) {
        Type elementType = sim::getAggregateElementType(sourceArray, ordinal);
        Value element = sim::SimAggregateExtractOp::create(
            builder, location, elementType, value, ordinal);
        FailureOr<Value> converted = convert(
            element, containerElement, sourceSigned, location, targetSigned);
        if (failed(converted))
          return failure();
        Value index =
            arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                      builder.getI64IntegerAttr(ordinal));
        sim::SimContainerWriteOp::create(builder, location, container, index,
                                         *converted);
      }
      return container;
    }
    if (auto targetArray = dyn_cast<sim::UnpackedArrayType>(targetType)) {
      unsigned sourceCount = sim::getAggregateNumElements(sourceArray);
      unsigned targetCount = sim::getAggregateNumElements(targetArray);
      if (sourceCount != targetCount) {
        emitError(location)
            << "cannot convert unpacked array " << value.getType() << " to "
            << targetType << " because their sizes differ";
        return failure();
      }
      SmallVector<Value> elements;
      elements.reserve(sourceCount);
      for (unsigned ordinal = 0; ordinal < sourceCount; ++ordinal) {
        Type sourceElement = sim::getAggregateElementType(sourceArray, ordinal);
        Type targetElement = sim::getAggregateElementType(targetArray, ordinal);
        Value element = sim::SimAggregateExtractOp::create(
            builder, location, sourceElement, value, ordinal);
        FailureOr<Value> converted = convert(
            element, targetElement, sourceSigned, location, targetSigned);
        if (failed(converted))
          return failure();
        elements.push_back(*converted);
      }
      return sim::SimAggregateConstructOp::create(builder, location, targetType,
                                                  elements)
          .getResult();
    }
  }
  if (sim::isAggregateType(value.getType())) {
    Type scalarType = sim::getPackedScalarType(value.getType());
    if (!scalarType) {
      emitError(location) << "cannot convert unpacked aggregate "
                          << value.getType() << " to " << targetType;
      return failure();
    }
    Value flattened =
        sim::SimPackedFlattenOp::create(builder, location, scalarType, value);
    return convert(flattened, targetType, sourceSigned, location, targetSigned);
  }
  if (sim::isAggregateType(targetType)) {
    Type scalarType = sim::getPackedScalarType(targetType);
    if (!scalarType) {
      emitError(location) << "cannot convert " << value.getType()
                          << " to unpacked aggregate " << targetType;
      return failure();
    }
    FailureOr<Value> converted =
        convert(value, scalarType, sourceSigned, location, targetSigned);
    if (failed(converted))
      return failure();
    return sim::SimPackedUnflattenOp::create(builder, location, targetType,
                                             *converted)
        .getResult();
  }
  if (auto sourceInt = dyn_cast<IntegerType>(value.getType())) {
    if (auto targetInt = dyn_cast<IntegerType>(targetType)) {
      if (sourceInt.getWidth() > targetInt.getWidth())
        return arith::TruncIOp::create(builder, location, targetInt, value)
            .getResult();
      if (sourceInt.getWidth() < targetInt.getWidth()) {
        if (sourceSigned)
          return arith::ExtSIOp::create(builder, location, targetInt, value)
              .getResult();
        return arith::ExtUIOp::create(builder, location, targetInt, value)
            .getResult();
      }
    }
    if (auto targetLogic = dyn_cast<sim::LogicType>(targetType)) {
      Value resized = value;
      auto intermediate =
          IntegerType::get(value.getContext(), targetLogic.getWidth());
      if (sourceInt != intermediate) {
        FailureOr<Value> converted =
            convert(value, intermediate, sourceSigned, location);
        if (failed(converted))
          return failure();
        resized = *converted;
      }
      return sim::SimLogicFromBitsOp::create(builder, location, targetLogic,
                                             resized)
          .getResult();
    }
  }
  if (auto sourceLogic = dyn_cast<sim::LogicType>(value.getType())) {
    if (auto targetLogic = dyn_cast<sim::LogicType>(targetType))
      return sim::SimLogicResizeOp::create(builder, location, targetLogic,
                                           value,
                                           builder.getBoolAttr(sourceSigned))
          .getResult();
    if (auto targetInt = dyn_cast<IntegerType>(targetType)) {
      Value resized = value;
      if (sourceLogic.getWidth() != targetInt.getWidth())
        resized =
            sim::SimLogicResizeOp::create(
                builder, location,
                sim::LogicType::get(value.getContext(), targetInt.getWidth()),
                value, builder.getBoolAttr(sourceSigned))
                .getResult();
      return sim::SimLogicToBitsOp::create(builder, location, targetInt,
                                           resized)
          .getResult();
    }
  }
  emitError(location) << "unsupported normalized conversion from "
                      << value.getType() << " to " << targetType;
  return failure();
}

FailureOr<Value> UnitLowering::toPackedScalar(Value value, Location location) {
  Type scalarType = sim::getPackedScalarType(value.getType());
  if (!scalarType) {
    emitError(location) << "operand is not a packed value: " << value.getType();
    return failure();
  }
  if (scalarType == value.getType())
    return value;
  return sim::SimPackedFlattenOp::create(builder, location, scalarType, value)
      .getResult();
}

std::pair<Value, Value> UnitLowering::splitKnownBits(Value scalar,
                                                     Location location) {
  auto logic = dyn_cast<sim::LogicType>(scalar.getType());
  if (!logic)
    return {scalar,
            arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                      builder.getBoolAttr(true))};
  Value bits = sim::SimLogicToBitsOp::create(
      builder, location, builder.getIntegerType(logic.getWidth()), scalar);
  Value roundTrip =
      sim::SimLogicFromBitsOp::create(builder, location, logic, bits);
  Value known = sim::SimLogicCompareOp::create(
      builder, location, builder.getI1Type(), sim::CompareKind::CaseEq, scalar,
      roundTrip);
  return {bits, known};
}

FailureOr<Value> UnitLowering::convertIndexToI64(Value bits, bool sourceSigned,
                                                 Location location) {
  auto type = dyn_cast<IntegerType>(bits.getType());
  if (!type || type.getWidth() <= 64)
    return convert(bits, builder.getI64Type(), sourceSigned, location);
  unsigned width = type.getWidth();
  auto bound = [&](const APInt &value) -> Value {
    return arith::ConstantOp::create(builder, location, type,
                                     builder.getIntegerAttr(type, value));
  };
  Value maximum = bound(APInt::getSignedMaxValue(64).sext(width));
  Value above = arith::CmpIOp::create(builder, location,
                                      sourceSigned ? arith::CmpIPredicate::sgt
                                                   : arith::CmpIPredicate::ugt,
                                      bits, maximum);
  Value saturated =
      arith::SelectOp::create(builder, location, above, maximum, bits);
  if (sourceSigned) {
    Value minimum = bound(APInt::getSignedMinValue(64).sext(width));
    Value below = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::slt, bits, minimum);
    saturated =
        arith::SelectOp::create(builder, location, below, minimum, saturated);
  }
  return arith::TruncIOp::create(builder, location, builder.getI64Type(),
                                 saturated)
      .getResult();
}

FailureOr<Value> UnitLowering::toContainerIndex(Value value, bool sourceSigned,
                                                Location location,
                                                bool saturate) {
  FailureOr<Value> scalar = toPackedScalar(value, location);
  if (failed(scalar))
    return failure();

  Value index = *scalar;
  Value known;
  if (isa<sim::LogicType>(index.getType()))
    std::tie(index, known) = splitKnownBits(index, location);

  FailureOr<Value> converted =
      saturate ? convertIndexToI64(index, sourceSigned, location)
               : convert(index, builder.getI64Type(), sourceSigned, location);
  if (failed(converted))
    return failure();
  if (!known)
    return *converted;

  Value invalid = arith::ConstantOp::create(
      builder, location, builder.getI64Type(), builder.getI64IntegerAttr(-1));
  return arith::SelectOp::create(builder, location, known, *converted, invalid)
      .getResult();
}

FailureOr<Value> UnitLowering::toIntegerArgumentIndex(Value value,
                                                      Operation *actual,
                                                      Location location) {
  FailureOr<Value> scalar = toPackedScalar(value, location);
  if (failed(scalar))
    return failure();
  Type integer =
      isa<sim::LogicType>((*scalar).getType())
          ? Type(sim::LogicType::get(function.getContext(), 32))
          : Type(builder.getI32Type());
  FailureOr<Value> converted =
      convert(*scalar, integer, isSignedNode(actual), location);
  if (failed(converted))
    return failure();
  return toContainerIndex(*converted, /*sourceSigned=*/true, location);
}

FailureOr<Value> UnitLowering::toArrayIndex(Value value, bool sourceSigned,
                                            Location location) {
  FailureOr<Value> scalar = toPackedScalar(value, location);
  if (failed(scalar))
    return failure();
  std::optional<unsigned> width = sim::getPackedWidth((*scalar).getType());
  if (!width || *width > std::numeric_limits<unsigned>::max() - 1) {
    emitError(location) << "array index is too wide to normalize";
    return failure();
  }
  unsigned widenedWidth = std::max(*width, 64u) + 1;
  Type widenedType =
      isa<sim::LogicType>((*scalar).getType())
          ? Type(sim::LogicType::get(function.getContext(), widenedWidth))
          : Type(IntegerType::get(function.getContext(), widenedWidth));
  return convert(*scalar, widenedType, sourceSigned, location);
}

FailureOr<Value> UnitLowering::formatTaggedUnionPattern(Value value,
                                                        Type semanticType,
                                                        ArrayAttr enumFormats,
                                                        Location location) {
  auto unionType = dyn_cast<sim::UnpackedUnionType>(value.getType());
  auto sourceType = dyn_cast<semantic::SourceAggregateType>(semanticType);
  if (!unionType || !unionType.getIsTagged() || !sourceType ||
      !sourceType.getIsUnion() || !sourceType.getIsTagged() ||
      sourceType.getFields().size() != unionType.getFields().size())
    return failure();

  Type stringType = sim::StringType::get(function.getContext());
  auto literal = [&](StringRef text) {
    return sim::SimStringLiteralOp::create(builder, location, stringType, text)
        .getResult();
  };
  Value pattern = literal("'{}");
  for (auto [index, attribute] : llvm::enumerate(unionType.getFields())) {
    auto field = cast<sim::FieldAttr>(attribute);
    auto sourceField = cast<DictionaryAttr>(sourceType.getFields()[index]);
    Type sourceFieldType = cast<TypeAttr>(sourceField.get("type")).getValue();
    Type fieldType = field.getType();
    Value candidate;
    if (isa<semantic::VoidType>(sourceFieldType)) {
      candidate =
          literal((Twine("'{") + field.getName().getValue() + "}").str());
    } else {
      Value member = sim::SimUnionExtractOp::create(builder, location,
                                                    fieldType, value, index);
      FailureOr<Value> formatted = formatAssignmentPattern(
          member, sourceFieldType, enumFormats, location);
      if (failed(formatted))
        return failure();
      SmallVector<Value> parts{
          literal((Twine("'{") + field.getName().getValue() + ":").str()),
          *formatted, literal("}")};
      candidate =
          sim::SimStringConcatOp::create(builder, location, stringType, parts);
    }
    Value active = sim::SimUnionIsActiveOp::create(
        builder, location, builder.getI1Type(), value, index);
    pattern =
        arith::SelectOp::create(builder, location, active, candidate, pattern);
  }
  return pattern;
}

FailureOr<Value> UnitLowering::truthValue(Value value, Location location) {
  // IEEE 1800-2017 12.4 reads a condition as `expression != 0`. A handle has
  // no zero to compare against, so the null handle 8.4 gives it stands in and
  // the surviving handles are the true ones.
  Type type = value.getType();
  Value null;
  if (isa<sim::ChandleType>(type))
    null = sim::SimChandleNullOp::create(builder, location);
  else if (isa<sim::ProcessType>(type))
    null = sim::SimProcessNullOp::create(builder, location);
  else if (isa<sim::ClassHandleType>(type))
    null = sim::SimClassNullOp::create(builder, location, type);
  else if (isa<sim::CovergroupHandleType>(type))
    null = sim::SimCovergroupNullOp::create(builder, location, type);
  else if (isa<sim::EventType>(type))
    null = sim::SimEventNullOp::create(builder, location, type);
  else if (isa<sim::VirtualInterfaceType>(type))
    null = sim::SimVirtualInterfaceNullOp::create(builder, location, type);
  else if (isa<sim::SemaphoreType, sim::MailboxType>(type))
    null = sim::SimManagedNullOp::create(builder, location, type);
  if (null) {
    FailureOr<Value> isNull = conditionalEqual(value, null, type, location,
                                               /*caseEquality=*/true);
    if (failed(isNull))
      return failure();
    return arith::XOrIOp::create(
               builder, location, *isNull,
               arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                         builder.getBoolAttr(true)))
        .getResult();
  }
  if (isa<sim::StringType>(value.getType())) {
    Value length = sim::SimStringLengthOp::create(builder, location,
                                                  builder.getI64Type(), value);
    Value zero = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                 length, zero)
        .getResult();
  }
  if (isa<FloatType>(value.getType())) {
    Value zero =
        arith::ConstantOp::create(builder, location, value.getType(),
                                  builder.getFloatAttr(value.getType(), 0.0));
    return arith::CmpFOp::create(builder, location, arith::CmpFPredicate::UNE,
                                 value, zero)
        .getResult();
  }
  FailureOr<Value> scalar = toPackedScalar(value, location);
  if (failed(scalar))
    return failure();
  value = *scalar;
  if (isa<sim::LogicType>(value.getType()))
    return sim::SimLogicIsTrueOp::create(builder, location, builder.getI1Type(),
                                         value)
        .getResult();
  auto integer = dyn_cast<IntegerType>(value.getType());
  if (!integer) {
    emitError(location) << "condition is not a packed value: "
                        << value.getType();
    return failure();
  }
  Value zero = arith::ConstantOp::create(builder, location, integer,
                                         builder.getIntegerAttr(integer, 0));
  return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                               value, zero)
      .getResult();
}

FailureOr<Value> UnitLowering::toLogic(Value value, Location location) {
  FailureOr<Value> scalar = toPackedScalar(value, location);
  if (failed(scalar))
    return failure();
  value = *scalar;
  if (isa<sim::LogicType>(value.getType()))
    return value;
  auto integer = dyn_cast<IntegerType>(value.getType());
  if (!integer) {
    emitError(location) << "operand is not a packed value: " << value.getType();
    return failure();
  }
  return sim::SimLogicFromBitsOp::create(
             builder, location,
             sim::LogicType::get(function.getContext(), integer.getWidth()),
             value)
      .getResult();
}

LogicalResult
UnitLowering::emitFunctionReturn(Location location,
                                 std::optional<Value> explicitResult,
                                 bool resultSigned, bool emitBlockEventEnd) {
  auto blockEventTarget = cov::get<cov::BlockEventTargetId>(function);
  if (function.getEntryKind() == sim::EntryKind::Task) {
    if (explicitResult) {
      emitError(location) << "task return cannot carry a value";
      return failure();
    }
    if (emitBlockEventEnd && coverageBlockEventStarted && blockEventTarget)
      emitCovergroupBlockEvent(blockEventTarget.getValue().getZExtValue(),
                               /*eventKind=*/1, location);
    for (StringRef path : copyOutPaths) {
      Value storage = lvalues.lookup(path);
      Value destination = copyOutDestinations.lookup(path);
      if (!storage || !destination || !isa<sim::RefType>(storage.getType()) ||
          storage.getType() != destination.getType()) {
        function.emitError()
            << "task copy-out formal has inconsistent activation storage: "
            << path;
        return failure();
      }
      Value value = sim::SimRefLoadOp::create(
          builder, location,
          cast<sim::RefType>(storage.getType()).getElementType(), storage);
      if (failed(storeReference(destination, value, location)))
        return failure();
    }
    if (hasVPIFrameInstrumentation()) {
      if (emitBlockEventEnd)
        emitVPIFrameLeaves(0, location);
      else
        sim::SimVPIFrameObservationEndOp::create(builder, location,
                                                 getVPIObservedRefs());
    }
    if (taskControlActivation)
      sim::SimControlLeaveOp::create(builder, location, taskControlActivation);
    sim::SimReturnOp::create(builder, location, ValueRange{});
    return success();
  }
  if (function.getEntryKind() != sim::EntryKind::Function) {
    if (explicitResult) {
      emitError(location) << "non-function entry cannot return a value";
      return failure();
    }
    if (emitBlockEventEnd && coverageBlockEventStarted && blockEventTarget)
      emitCovergroupBlockEvent(blockEventTarget.getValue().getZExtValue(),
                               /*eventKind=*/1, location);
    if (hasVPIFrameInstrumentation()) {
      if (emitBlockEventEnd)
        emitVPIFrameLeaves(0, location);
      else
        sim::SimVPIFrameObservationEndOp::create(builder, location,
                                                 getVPIObservedRefs());
    }
    sim::SimReturnOp::create(builder, location, ValueRange{});
    return success();
  }

  TypeRange resultTypes = function.getFunctionType().getResults();
  bool hasPrimaryResult =
      !sim::has<sim::metadata::Constructor>(function) &&
      !sim::has<sim::metadata::StaticInitializer>(function) &&
      !sim::has<sim::metadata::VoidFunction>(function);
  if (!hasPrimaryResult && explicitResult) {
    emitError(location) << "constructor or initializer cannot return a value";
    return failure();
  }
  if (hasPrimaryResult && resultTypes.empty()) {
    function.emitError("function signature has no primary result");
    return failure();
  }
  SmallVector<Value> results;
  if (hasPrimaryResult) {
    if (explicitResult) {
      FailureOr<Value> converted =
          convert(*explicitResult, resultTypes.front(), resultSigned, location);
      if (failed(converted))
        return failure();
      // The value replaces that of the implicit variable, which a static
      // function keeps (IEEE 1800-2023 13.4.1, 13.4.2).
      if (Value variable = lvalues.lookup(returnPath);
          variable && descriptorIDs.contains(returnPath) &&
          failed(storeReference(variable, *converted, location)))
        return failure();
      results.push_back(cloneSequentialValue(*converted, location));
    } else {
      Value returnStorage = values.lookup(returnPath);
      if (returnStorage && isa<sim::RefType>(returnStorage.getType()))
        results.push_back(cloneSequentialValue(
            sim::SimRefLoadOp::create(
                builder, location,
                cast<sim::RefType>(returnStorage.getType()).getElementType(),
                returnStorage),
            location));
      else {
        Value defaultResult =
            createDefaultValue(builder, location, resultTypes.front());
        if (!defaultResult) {
          function.emitError("cannot materialize the default function result");
          return failure();
        }
        results.push_back(defaultResult);
      }
    }
  }

  unsigned copyOutResultOffset = hasPrimaryResult ? 1 : 0;
  if (resultTypes.size() != copyOutPaths.size() + copyOutResultOffset) {
    function.emitError()
        << "function copy-out result inventory is inconsistent (signature has "
        << resultTypes.size() << ", expected "
        << copyOutPaths.size() + copyOutResultOffset << ")";
    return failure();
  }
  for (auto [index, path] : llvm::enumerate(copyOutPaths)) {
    Value storage = lvalues.lookup(path);
    if (!storage || !isa<sim::RefType>(storage.getType())) {
      function.emitError() << "copy-out formal has no local storage: " << path;
      return failure();
    }
    Value value = sim::SimRefLoadOp::create(
        builder, location,
        cast<sim::RefType>(storage.getType()).getElementType(), storage);
    if (value.getType() != resultTypes[index + copyOutResultOffset]) {
      function.emitError("copy-out formal type does not match its result");
      return failure();
    }
    results.push_back(cloneSequentialValue(value, location));
  }
  if (emitBlockEventEnd && coverageBlockEventStarted && blockEventTarget)
    emitCovergroupBlockEvent(blockEventTarget.getValue().getZExtValue(),
                             /*eventKind=*/1, location);
  if (hasVPIFrameInstrumentation()) {
    if (emitBlockEventEnd)
      emitVPIFrameLeaves(0, location);
    else
      sim::SimVPIFrameObservationEndOp::create(builder, location,
                                               getVPIObservedRefs());
  }
  sim::SimReturnOp::create(builder, location, results);
  return success();
}

// $finish, $stop and $fatal latch design-wide termination (IEEE 1800-2023
// 20.2, 20.10); statements after a call that latched it must not execute.
LogicalResult UnitLowering::emitTerminationPoll(Location location) {
  Value requested = sim::SimTerminationRequestedOp::create(
      builder, location, builder.getI1Type(),
      function.getBody().front().getArgument(0));
  Block *terminate = addBlock();
  Block *resume = addBlock();
  cf::CondBranchOp::create(builder, location, requested, terminate,
                           ValueRange{}, resume, ValueRange{});
  setCurrent(terminate);
  if (randomPlanResult) {
    sim::SimReturnOp::create(
        builder, location,
        createDefaultValue(builder, location, randomPlanResult));
  } else if (function.getEntryKind() == sim::EntryKind::Observer) {
    SmallVector<Value> results;
    for (Type type : function.getFunctionType().getResults()) {
      Value result = createDefaultValue(builder, location, type);
      if (!result) {
        function.emitError(
            "cannot materialize a termination result for observer");
        return failure();
      }
      results.push_back(result);
    }
    sim::SimReturnOp::create(builder, location, results);
  } else if (failed(emitFunctionReturn(location, std::nullopt, false,
                                       /*emitBlockEventEnd=*/false))) {
    return failure();
  }
  setCurrent(resume);
  return success();
}

LogicalResult UnitLowering::emitRuntimeFatal(Location location,
                                             StringRef detail) {
  std::string file = "<unknown>";
  unsigned line = 0;
  if (auto source = location->findInstanceOf<FileLineColLoc>()) {
    file = source.getFilename().str();
    line = source.getLine();
  }
  std::string message =
      (Twine("FATAL: ") + file + ":" + Twine(line) + ": " + detail).str();
  for (size_t position = 0;
       (position = message.find('%', position)) != std::string::npos;
       position += 2)
    message.insert(position, 1, '%');

  Value context = function.getBody().front().getArgument(0);
  Value descriptor = arith::ConstantOp::create(
      builder, location, builder.getI32Type(),
      builder.getI32IntegerAttr(static_cast<int32_t>(0x80000002u)));
  Value item =
      sim::SimBytesConstantOp::create(builder, location, message).getResult();
  auto timeMultiplier = sim::get<sim::metadata::DelayScale>(function);
  StringAttr scope = getUnitDisplayScope();
  sim::SimDisplayOp::create(builder, location, context, descriptor,
                            ValueRange{item}, true, sim::Radix::Decimal,
                            builder.getDenseI32ArrayAttr({0}), scope,
                            StringAttr{}, timeMultiplier, IntegerAttr{});
  Value verbosity = arith::ConstantOp::create(
      builder, location, builder.getI32Type(), builder.getI32IntegerAttr(1));
  sim::SimFatalOp::create(builder, location, context, verbosity);
  // Fatal requests design-wide termination, but the current block still has
  // to satisfy the enclosing function's SSA signature. In particular,
  // timing observers are value-returning code units rather than semantic
  // functions, so emitFunctionReturn would otherwise choose a void return.
  SmallVector<Value> defaults;
  SmallVector<Type> resultTypes(function.getFunctionType().getResults());
  if (randomPlanResult)
    resultTypes.assign(1, randomPlanResult);
  for (Type type : resultTypes) {
    Value value = createDefaultValue(builder, location, type);
    if (!value) {
      function.emitError() << "cannot materialize fatal-path result for type "
                           << type;
      return failure();
    }
    defaults.push_back(value);
  }
  sim::SimReturnOp::create(builder, location, defaults);
  return success();
}

void UnitLowering::emitRuntimeWarning(Location location, StringRef detail) {
  emitRuntimeMessage(location, "WARNING", detail);
}

void UnitLowering::emitRuntimeError(Location location, StringRef detail) {
  // An error diagnostic counts toward the simulation's error total, as
  // $error does, and lets the simulation continue.
  sim::SimErrorOp::create(builder, location,
                          function.getBody().front().getArgument(0));
  emitRuntimeMessage(location, "ERROR", detail);
}

void UnitLowering::emitRuntimeMessage(Location location, StringRef severity,
                                      StringRef detail) {
  std::string file = "<unknown>";
  unsigned line = 0;
  if (auto source = location->findInstanceOf<FileLineColLoc>()) {
    file = source.getFilename().str();
    line = source.getLine();
  }
  std::string message =
      (Twine(severity) + ": " + file + ":" + Twine(line) + ": " + detail).str();
  for (size_t position = 0;
       (position = message.find('%', position)) != std::string::npos;
       position += 2)
    message.insert(position, 1, '%');

  Value context = function.getBody().front().getArgument(0);
  Value descriptor = arith::ConstantOp::create(
      builder, location, builder.getI32Type(),
      builder.getI32IntegerAttr(static_cast<int32_t>(0x80000002u)));
  Value item =
      sim::SimBytesConstantOp::create(builder, location, message).getResult();
  auto timeMultiplier = sim::get<sim::metadata::DelayScale>(function);
  StringAttr scope = getUnitDisplayScope();
  sim::SimDisplayOp::create(builder, location, context, descriptor,
                            ValueRange{item}, true, sim::Radix::Decimal,
                            builder.getDenseI32ArrayAttr({0}), scope,
                            StringAttr{}, timeMultiplier, IntegerAttr{});
}

// Unsized numeric literals whose most-significant four-state bit is unknown
// fill that bit through a wider context, and an unbased unsized literal ('0,
// '1, 'x, 'z) fills it with its only bit whatever its value (IEEE 1800-2023
// 5.7.1). Slang sizes such a literal to its context except under a cast to an
// enum, which converts its operand to the base type (6.24.1, 6.19.4): the
// conversion widens the self-determined literal, so `e_t'('1)` is all ones.
static bool fillsWidened(Operation *source, Type targetType) {
  std::optional<unsigned> sourceWidth = getUnsizedUnknownFillWidth(source);
  if (!sourceWidth && isa<semantic::SVUnbasedUnsizedIntegerLiteralOp>(source))
    if (FailureOr<Type> type = queryNormalizedSemanticType(source);
        succeeded(type))
      if (Type scalar = sim::getPackedScalarType(*type))
        sourceWidth = sim::getPackedWidth(scalar);
  if (!sourceWidth)
    return false;
  Type targetScalar = sim::getPackedScalarType(targetType);
  std::optional<unsigned> targetWidth =
      targetScalar ? sim::getPackedWidth(targetScalar) : std::nullopt;
  return targetWidth && *targetWidth > *sourceWidth;
}

// Slang represents context-determined integral conversions explicitly.  Their
// target signedness controls widening (for example, a signed operand in a
// common unsigned binary or case context must be zero-extended), unlike an
// ordinary assignment conversion, which extends according to the source.
FailureOr<Value> UnitLowering::lowerContextDeterminedExpression(Operation *op) {
  // Safe constraint evaluation may have supplied this conversion's complete
  // value, including an unknown-plane projection. Re-entering its operand
  // would bypass that value and could repeat a guarded read.
  if (auto captured = expressionCaptures.find(op);
      captured != expressionCaptures.end())
    return captured->second;
  auto conversion = dyn_cast<semantic::SVConversionExpressionOp>(op);
  SmallVector<Operation *> children =
      conversion ? getChildren(conversion) : SmallVector<Operation *>{};
  if (!conversion || children.size() != 1)
    return lowerExpression(op);
  // An explicit cast is self-determined even when it appears as an operand
  // of a comparison. Its signed result type must not sign-extend an unsigned
  // packed source (for example int'(a two-bit enum member)).
  if (auto implicit = op->getAttrOfType<BoolAttr>("is_implicit");
      implicit && !implicit.getValue())
    return lowerExpression(op);
  FailureOr<Type> target = queryNormalizedSemanticType(op);
  if (failed(target) || !sim::getPackedScalarType(*target))
    return lowerExpression(op);
  if (auto streaming = dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(
          children.front()))
    return lowerStreaming(streaming, *target);
  FailureOr<Value> input = lowerExpression(children.front());
  if (failed(input))
    return failure();
  bool signedConversion = sim::getPackedScalarType((*input).getType())
                              ? isSignedNode(op)
                              : isSignedNode(children.front());
  signedConversion |= fillsWidened(children.front(), *target);
  return convert(*input, *target, signedConversion, getSemanticLocation(op),
                 isSignedNode(op));
}

FailureOr<Value> UnitLowering::lowerSequenceEndpoint(Operation *expression) {
  auto instance =
      dyn_cast<semantic::SVAssertionInstanceExpressionOp>(expression);
  auto type = instance ? instance->getAttrOfType<TypeAttr>("semantic_type")
                       : TypeAttr{};
  if (!type || !isa<semantic::SequenceType>(type.getValue()))
    return Value{};
  Value endpoint = values.lookup(instance.getReferencedPath());
  if (!endpoint || !isa<sim::EventType>(endpoint.getType()))
    return emitError(getSemanticLocation(instance))
               << "sequence has no prepared endpoint event for '"
               << instance.getReferencedPath() << "' in "
               << function.getSymName(),
           failure();
  return endpoint;
}

/// Whether `op` names a variable or a part of one, from which the select or
/// member access around it selects.
static bool isSelectedFrom(Operation *op) {
  Operation *parent = op->getParentOp();
  return isa<semantic::SVNamedValueExpressionOp,
             semantic::SVHierarchicalValueExpressionOp,
             semantic::SVMemberAccessExpressionOp,
             semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp>(op) &&
         isa_and_nonnull<semantic::SVMemberAccessExpressionOp,
                         semantic::SVElementSelectExpressionOp,
                         semantic::SVRangeSelectExpressionOp>(parent) &&
         getChildren(parent).front() == op;
}

Value UnitLowering::getContextStorage(uint64_t id, Type type) {
  return sim::SimContextStorageOp::create(
      builder, function.getLoc(),
      sim::RefType::get(function.getContext(), type),
      function.getBody().front().getArgument(0), id);
}

void UnitLowering::setReleaseOwner(Operation *node, int64_t epoch) {
  auto owner = sim::get<sim::metadata::ReleaseOwnerStorage>(node);
  if (!owner)
    return;
  Location location = getSemanticLocation(node);
  Value storage = getContextStorage(owner.getInt(), builder.getI64Type());
  Value active = arith::ConstantIntOp::create(builder, location, epoch, 64);
  sim::SimRefStoreOp::create(builder, location, active, storage);
}

void UnitLowering::releaseReevaluatedBits(Value target, Operation *node) {
  Location location = getSemanticLocation(node);
  auto release = [&](Value part) {
    sim::SimReleaseOverrideOp::create(builder, location, part,
                                      /*is_assign=*/false,
                                      /*reevaluated=*/true);
  };
  if (auto owner = sim::get<sim::metadata::ReleaseOwnerStorage>(node)) {
    Type i64 = builder.getI64Type();
    Value active = sim::SimRefLoadOp::create(
        builder, location, i64, getContextStorage(owner.getInt(), i64));
    Value none = arith::ConstantIntOp::create(builder, location, 0, 64);
    Value evaluated = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, active, none);
    Block *keep = addBlock();
    Block *resume = addBlock();
    cf::CondBranchOp::create(builder, location, evaluated, keep, resume);
    setCurrent(keep);
    release(target);
    cf::BranchOp::create(builder, location, resume);
    setCurrent(resume);
  }
  auto parts = sim::get<sim::metadata::ReleaseReevaluatedBits>(node);
  if (!parts)
    return;
  Type type = cast<sim::RefType>(target.getType()).getElementType();
  std::optional<unsigned> width = getOverrideBitWidth(type);
  Type scalar = sim::getPackedScalarType(type);
  for (size_t index = 0; index != parts.size(); index += 2) {
    const int64_t offset = parts[index], size = parts[index + 1];
    if (offset == 0 && size == *width) {
      release(target);
      continue;
    }
    // The stale value of an element of an unpacked variable does show.
    if (!scalar)
      continue;
    MLIRContext *context = function.getContext();
    Type bits = isa<sim::LogicType>(scalar)
                    ? Type(sim::LogicType::get(context, size))
                    : Type(builder.getIntegerType(size));
    release(sim::SimRefExtractOp::create(
        builder, location, sim::RefType::get(context, bits), target,
        builder.getI64IntegerAttr(offset)));
  }
}

void UnitLowering::advanceReleaseEpochs(Operation *node) {
  auto epochs = sim::get<sim::metadata::ReleaseEpochStorage>(node);
  if (!epochs)
    return;
  Location location = getSemanticLocation(node);
  Type i64 = builder.getI64Type();
  Value active;
  if (auto owner = sim::get<sim::metadata::ReleaseOwnerStorage>(node))
    active = sim::SimRefLoadOp::create(builder, location, i64,
                                       getContextStorage(owner.getInt(), i64));
  for (int64_t epoch : epochs.asArrayRef()) {
    Value storage = getContextStorage(epoch, i64);
    Value count = sim::SimRefLoadOp::create(builder, location, i64, storage);
    Value step = arith::ConstantIntOp::create(builder, location, 1, 64);
    if (active) {
      Value id = arith::ConstantIntOp::create(builder, location, epoch, 64);
      Value owns = arith::CmpIOp::create(builder, location,
                                         arith::CmpIPredicate::eq, active, id);
      step = arith::ExtUIOp::create(builder, location, i64, owns);
    }
    Value next = arith::AddIOp::create(builder, location, count, step);
    sim::SimRefStoreOp::create(builder, location, next, storage);
  }
}

FailureOr<Value> UnitLowering::lowerExpression(Operation *op, bool lvalue) {
  // Follow the base of an excluded receiver through selects. Each index
  // and each argument is still a read in its own right (9.2.2.2.1, 9.4.2.2).
  bool selecting = excludingReceiver && isSelectedFrom(op);
  // In v.obj.x the virtual variable is an independent input (25.9).
  if (selecting)
    if (auto type = op->getAttrOfType<TypeAttr>("semantic_type"))
      selecting = !isa<semantic::VirtualInterfaceType>(type.getValue());
  // A function that gives the object keeps its own reads as inputs.
  if (!selecting && (!sensitivityExcluded || excludingReceiver) &&
      infersProceduralSensitivity() && isClassReceiver(op) &&
      !isa<semantic::SVCallExpressionOp>(op))
    selecting =
        !implicitEventDependencies || onlyTarget(op, /*includeActuals=*/true);
  // A virtual interface that only selects a target is no input.
  if (!selecting && !sensitivityExcluded && infersProceduralSensitivity() &&
      isVirtualReceiver(op))
    selecting = onlyTarget(op);
  bool element = !lvalue && !selecting &&
                 isa<semantic::SVMemberAccessExpressionOp,
                     semantic::SVElementSelectExpressionOp,
                     semantic::SVRangeSelectExpressionOp>(op) &&
                 recordContainerElement(op);
  llvm::SaveAndRestore excluded(
      sensitivityExcluded,
      element || selecting || (sensitivityExcluded && !excludingReceiver));
  llvm::SaveAndRestore selectingObject(excludingReceiver, selecting);
  // An expression lowered for its value inside a write target, such as an
  // index, reads: only the target's own selection chain is written.
  llvm::SaveAndRestore<bool> writeTarget(capturingWriteTarget,
                                         capturingWriteTarget && lvalue);
  llvm::SaveAndRestore<bool> updateTarget(capturingUpdateTarget,
                                          capturingUpdateTarget && lvalue);
  llvm::SaveAndRestore<bool> sensitiveWriteTarget(
      sensitiveImplicitEventWriteTarget,
      sensitiveImplicitEventWriteTarget && lvalue);
  if (!lvalue && isa<semantic::SVAssertionInstanceExpressionOp>(op)) {
    FailureOr<Value> endpoint = lowerSequenceEndpoint(op);
    if (failed(endpoint) || *endpoint)
      return endpoint;
  }
  if (lvalue)
    if (Value captured = lvalueExpressionCaptures.lookup(op))
      return captured;
  if (!lvalue) {
    if (Value captured = expressionCaptures.lookup(op))
      return captured;
    if (!actualSelectors.empty())
      for (const ActualSelector &selector : actualSelectors)
        if (selector.expression == op)
          return lowerActualSelector(selector);
    // IEEE 1800-2023 16.5.1: the sampled value of a const cast, and its past
    // value too, is the current value of its argument.
    if (isConstCast(op) && (sampleAssertionValues || sampleAssertionDefaults ||
                            clockedHistoryRead)) {
      llvm::SaveAndRestore sampled(sampleAssertionValues, false);
      llvm::SaveAndRestore defaults(sampleAssertionDefaults, false);
      std::optional<ClockedHistoryRead> read =
          std::exchange(clockedHistoryRead, std::nullopt);
      FailureOr<Value> current = lowerExpression(op);
      clockedHistoryRead = read;
      return current;
    }
    if (sampleAssertionValues && sim::get<sim::metadata::Observer>(op) &&
        readsDynamicContainerValue(op) && canBindStaticObserver(op)) {
      if (clockedHistoryRead)
        return lowerClockedHistoryOperand(op, getSemanticLocation(op));
      return lowerSampledDynamicValue(op);
    }
    if (sim::has<sim::metadata::RandomArithmeticOperand>(op)) {
      emitError(op->getLoc())
          << "random arithmetic formal operand was not bound before lowering";
      return failure();
    }
    if (auto count = sim::get<sim::metadata::RandomEvaluationInputs>(op)) {
      // Constraint creation has already evaluated the retained input
      // inventory and checked its validity. Structural proposal definitions
      // consume the expanded return value, just as the residual encoder does.
      auto children = getChildren(op);
      if (count.getValue().isNegative() ||
          count.getValue().getActiveBits() > 64 ||
          count.getValue().getZExtValue() + 1 != children.size())
        return failure();
      FailureOr<Type> type = getNormalizedSemanticType(op);
      FailureOr<Value> value = lowerExpression(children.back());
      if (failed(type) || failed(value))
        return failure();
      auto sourceType =
          children.back()->getAttrOfType<TypeAttr>("semantic_type");
      return convert(*value, *type,
                     sourceType && isSignedSemanticType(sourceType.getValue()),
                     getSemanticLocation(op));
    }
  }
  if (isModportAccess(op)) {
    ModportAccess binding;
    if (failed(bindModport(op, binding)))
      return failure();
    llvm::SaveAndRestore active(modport, &binding);
    return lowerExpression(getChildren(op).back(), lvalue);
  }
  if (auto variable = sim::get<sim::metadata::RandomVariable>(op)) {
    const APInt &indexValue = variable.getValue();
    // Assertion sampling requests an addressable base even for an rvalue
    // select, and a candidate of the solve for a free checker variable has only
    // a value.
    if ((lvalue && !sampleAssertionValues) || indexValue.isNegative() ||
        indexValue.getActiveBits() > 64 ||
        indexValue.getZExtValue() >= randomizeCandidateValues.size()) {
      emitError(getSemanticLocation(op))
          << "randomization candidate binding is invalid";
      return failure();
    }
    uint64_t index = indexValue.getZExtValue();
    return randomizeCandidateValues[index];
  }
  if (isa<semantic::SVEmptyArgumentExpressionOp>(op)) {
    if (expressionPlaceholder)
      return expressionPlaceholder;
    emitError(getSemanticLocation(op))
        << "empty expression placeholder has no resolved value";
    return failure();
  }
  if (auto value = dyn_cast<semantic::SVHighZValueExpressionOp>(op))
    return lowerHighZValue(value);
  if (auto read = dyn_cast<semantic::SVHighZReferenceExpressionOp>(op))
    return lowerHighZReference(read);
  if (isa<semantic::SVUnboundedLiteralOp>(op)) {
    if (unboundedPlaceholder)
      return unboundedPlaceholder;
    emitError(getSemanticLocation(op))
        << "unbounded literal has no resolved container bound";
    return failure();
  }
  if (isa<semantic::SVLValueReferenceExpressionOp>(op)) {
    if (lvalueReferencePlaceholder)
      return lvalueReferencePlaceholder;
    emitError(getSemanticLocation(op))
        << "lvalue-reference placeholder has no resolved value";
    return failure();
  }
  // Slices, containers and invalid addresses may still request the value
  // of a folded index. They use the same constant as an in-range element.
  if (!lvalue &&
      isa_and_nonnull<semantic::SVElementSelectExpressionOp,
                      semantic::SVRangeSelectExpressionOp>(op->getParentOp()) &&
      op->getPrevNode() && op->hasAttr(foldedConstantAttrName))
    return lowerLiteral(op);
  if (!sampleAssertionValues && !sampleAssertionDefaults &&
      sim::has<sim::metadata::StaticNetConstant>(op) &&
      isa<semantic::SVNamedValueExpressionOp,
          semantic::SVHierarchicalValueExpressionOp>(op)) {
    if (lvalue) {
      emitError(getSemanticLocation(op))
          << "constant named value is not an lvalue";
      return failure();
    }
    return lowerLiteral(op);
  }
  if (denotesClockingEvent(op)) {
    auto path = op->getAttrOfType<StringAttr>(clockingEventPathAttrName);
    if (!path) {
      emitError(getSemanticLocation(op))
          << "clocking block has no directly addressable event signal";
      return failure();
    }
    return lowerReferencedValue(op, path.getValue(), lvalue);
  }
  if (op->hasAttr(clockingVariableAttrName))
    return lowerStaticClockingVariable(op, lvalue);
  if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(op))
    return watchWholeContainerRead(op, lowerNamedValue(named, lvalue), lvalue);
  if (auto interface = dyn_cast<semantic::SVArbitrarySymbolExpressionOp>(op)) {
    if (lvalue) {
      emitError(getSemanticLocation(op))
          << "an interface instance is not an assignable value";
      return failure();
    }
    FailureOr<Type> type = getNormalizedSemanticType(op);
    if (failed(type))
      return failure();
    Location location = getSemanticLocation(op);
    auto lowerInterfaceReference = [&](auto &&self, StringRef path,
                                       Type referenceType) -> FailureOr<Value> {
      if (auto virtualType =
              dyn_cast<sim::VirtualInterfaceType>(referenceType)) {
        auto scope = snapshot.scopes.find(builder.getStringAttr(path));
        if (scope == snapshot.scopes.end() || scope->second.id == 0) {
          emitError(location)
              << "interface reference has no executable elaborated scope: "
              << path;
          return failure();
        }
        return sim::SimVirtualInterfaceBindOp::create(
                   builder, location, virtualType,
                   builder.getI64IntegerAttr(scope->second.id))
            .getResult();
      }

      auto array = dyn_cast<sim::UnpackedArrayType>(referenceType);
      if (!array) {
        emitError(location)
            << "interface reference has no executable value type: "
            << referenceType;
        return failure();
      }

      unsigned count = sim::getAggregateNumElements(array);
      SmallVector<Value> elements;
      elements.reserve(count);
      int64_t index = array.getLeft();
      int64_t step = array.getLeft() <= array.getRight() ? 1 : -1;
      for (unsigned ordinal = 0; ordinal < count; ++ordinal) {
        std::string elementPath =
            (Twine(path) + "[" + Twine(index) + "]").str();
        FailureOr<Value> element =
            self(self, elementPath, array.getElementType());
        if (failed(element))
          return failure();
        elements.push_back(*element);
        // Do not step beyond the declared range after its final element. In
        // particular, a valid range may end at INT64_MIN or INT64_MAX.
        if (ordinal + 1 < count)
          index += step;
      }
      return sim::SimAggregateConstructOp::create(builder, location, array,
                                                  elements)
          .getResult();
    };
    return lowerInterfaceReference(lowerInterfaceReference,
                                   interface.getReferencedPath(), *type);
  }
  if (auto hierarchical =
          dyn_cast<semantic::SVHierarchicalValueExpressionOp>(op)) {
    if (sampleAssertionDefaults && !lvalue && !getConstantSpelling(op))
      return lowerSampleDefault(op);
    return watchWholeContainerRead(
        op, lowerReferencedValue(op, hierarchical.getReferencedPath(), lvalue),
        lvalue);
  }
  if (isa<semantic::SVIntegerLiteralOp,
          semantic::SVUnbasedUnsizedIntegerLiteralOp>(op))
    return lowerLiteral(op);
  if (isa<semantic::SVStringLiteralOp>(op)) {
    FailureOr<Type> type = getNormalizedSemanticType(op);
    if (failed(type))
      return failure();
    return lowerStringLiteralValue(builder, op, *type, getSemanticLocation(op));
  }
  if (isa<semantic::SVRealLiteralOp, semantic::SVTimeLiteralOp>(op)) {
    Location location = getSemanticLocation(op);
    FailureOr<Type> type = getNormalizedSemanticType(op);
    auto spelling = op->getAttrOfType<StringAttr>("constant_value");
    if (failed(type) || !spelling || !isa<FloatType>(*type)) {
      emitError(location) << "malformed floating-point literal";
      return failure();
    }
    double value = 0.0;
    if (spelling.getValue().getAsDouble(value)) {
      emitError(location) << "floating-point literal is not representable";
      return failure();
    }
    // The importer already scaled a time literal to the lexical time unit,
    // and rounded it to the lexical precision where the language revision
    // requires that (IEEE 1800-2017 5.8).
    return arith::ConstantOp::create(builder, location, *type,
                                     builder.getFloatAttr(*type, value))
        .getResult();
  }
  if (isa<semantic::SVMinTypMaxExpressionOp>(op)) {
    SmallVector<Operation *> children = getChildren(op);
    auto selected = op->getAttrOfType<IntegerAttr>("selected_index");
    if (children.size() != 3 || !selected || selected.getValue().isNegative() ||
        selected.getValue().getActiveBits() > 64 ||
        selected.getValue().getZExtValue() >= children.size()) {
      emitError(getSemanticLocation(op))
          << "min:typ:max expression has no valid selected branch";
      return failure();
    }
    return lowerExpression(children[selected.getValue().getZExtValue()],
                           lvalue);
  }
  if (isa<semantic::SVConversionExpressionOp>(op)) {
    SmallVector<Operation *> children = getChildren(op);
    if (children.size() != 1) {
      unsupported(op) << " (conversion arity)";
      return failure();
    }
    // IEEE 1800-2017 13.4.1 uses an explicit cast to void to discard a
    // function result. Preserve evaluation (and therefore all side effects),
    // but no value conversion is needed for the enclosing statement.
    auto semanticTarget = op->getAttrOfType<TypeAttr>("semantic_type");
    if (semanticTarget && isa<semantic::VoidType>(semanticTarget.getValue()))
      return lowerExpression(children.front());
    FailureOr<Type> target = getNormalizedSemanticType(op);
    if (failed(target))
      return failure();
    // A string literal's packed representation is only an intermediate
    // expression type. Preserve the literal byte payload when an explicit
    // semantic conversion gives it string context. In particular, Slang
    // represents the empty literal as an 8-bit zero value; converting that
    // packed value would create a one-byte NUL string instead of an empty
    // string.
    // IEEE 1800-2017 5.9 gives the same literal a left-justified byte layout
    // when its target is an unpacked array of bytes, which its packed
    // representation cannot express either.
    bool unpackedByteArray = false;
    if (auto array = dyn_cast<sim::UnpackedArrayType>(*target)) {
      Type elementScalar = sim::getPackedScalarType(array.getElementType());
      std::optional<unsigned> elementWidth =
          elementScalar ? sim::getPackedWidth(elementScalar) : std::nullopt;
      unpackedByteArray = elementWidth && *elementWidth == 8;
    }
    if ((isa<sim::StringType>(*target) || unpackedByteArray) &&
        isa<semantic::SVStringLiteralOp>(children.front()))
      return lowerStringLiteralValue(builder, children.front(), *target,
                                     getSemanticLocation(op));
    if (isa<semantic::SVNullLiteralOp>(children.front()))
      if (Value null =
              createNullValue(builder, getSemanticLocation(op), *target))
        return null;
    // IEEE 1800-2017 11.4.11 leaves a null/null conditional typed as the
    // literal null. The surrounding conversion is what supplies a concrete
    // handle representation for both arms and the merge block.
    if (auto conditional =
            dyn_cast<semantic::SVConditionalExpressionOp>(children.front())) {
      auto conditionalType =
          conditional->getAttrOfType<TypeAttr>("semantic_type");
      if (conditionalType &&
          isa<semantic::NullType>(conditionalType.getValue()))
        return lowerConditionalExpression(conditional, *target);
    }
    if (auto streaming =
            dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(
                children.front()))
      return lowerStreaming(streaming, *target);
    FailureOr<Value> input = lowerExpression(children.front());
    if (failed(input))
      return failure();
    BoolAttr isImplicit = op->getAttrOfType<BoolAttr>("is_implicit");
    if (isImplicit && !isImplicit.getValue()) {
      if (sim::getFixedBitStreamPlan(*target))
        return convertFixedBitstreamTarget(
            *input, *target, getSemanticLocation(op),
            sim::has<sim::metadata::ClassBitstreamAllowHiddenRoot>(op));
      std::optional<BitStreamTargetShape> targetShape =
          getBitStreamTargetShape(*target);
      if (targetShape && targetShape->unboundedLeaves != 0) {
        std::optional<uint64_t> sourceWidth =
            fixedBitStreamWidth(input->getType());
        // A fixed-schema class is opaque in Simulation IR, so its width comes
        // from declaration inventory rather than its handle type. Keeping this
        // path packed lets class-to-container and class-to-greedy casts use one
        // recursive bulk export instead of the generic per-bit queue.
        if (!sourceWidth && isa<sim::ClassHandleType>(input->getType())) {
          IntegerAttr width =
              sim::get<sim::metadata::ClassBitstreamWidth>(children.front());
          if (width && !width.getValue().isNegative() &&
              !width.getValue().isZero() &&
              width.getValue().getActiveBits() <= 64)
            sourceWidth = width.getValue().getZExtValue();
        }
        if (sourceWidth && *sourceWidth != 0 &&
            *sourceWidth <= std::numeric_limits<unsigned>::max()) {
          Location location = getSemanticLocation(op);
          Type scalar =
              streamContainsFourState(input->getType())
                  ? Type(sim::LogicType::get(function.getContext(),
                                             *sourceWidth))
                  : Type(IntegerType::get(function.getContext(), *sourceWidth));
          FailureOr<Value> packed = convertExplicitBitstreamToPacked(
              *input, scalar, location,
              sim::has<sim::metadata::ClassBitstreamAllowHiddenRoot>(op));
          if (failed(packed))
            return failure();
          Value width = arith::ConstantOp::create(
              builder, location, builder.getI64Type(),
              builder.getI64IntegerAttr(*sourceWidth));
          return materializeCompositeBitStreamTarget(Value{}, width, *target,
                                                     location, *packed);
        }
        Location location = getSemanticLocation(op);
        bool fourState = streamContainsFourState(input->getType());
        FailureOr<Value> stream = createBitStream(fourState, location);
        if (failed(stream))
          return failure();
        Value zero =
            arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                      builder.getI64IntegerAttr(0));
        FailureOr<Value> end =
            appendToBitStream(*input, *stream, zero, fourState, location);
        if (failed(end))
          return failure();
        Value width = sim::SimContainerSizeOp::create(
            builder, location, builder.getI64Type(), *stream);
        return materializeCompositeBitStreamTarget(*stream, width, *target,
                                                   location);
      }
      if (Type targetScalar = sim::getPackedScalarType(*target)) {
        if (isa<sim::StringType>(input->getType()))
          return convertStringBitstream(*input, *target, targetScalar,
                                        getSemanticLocation(op));
        Type containerElement;
        if (auto array = dyn_cast<sim::DynamicArrayType>(input->getType()))
          containerElement = array.getElementType();
        else if (auto queue = dyn_cast<sim::QueueType>(input->getType()))
          containerElement = queue.getElementType();
        else if (auto associative =
                     dyn_cast<sim::AssocArrayType>(input->getType()))
          containerElement = associative.getElementType();
        if (containerElement) {
          if (sim::getPackedScalarType(containerElement))
            return convertContainerBitstream(*input, *target, targetScalar,
                                             containerElement,
                                             getSemanticLocation(op));
          return convertRecursiveBitstream(*input, *target, targetScalar,
                                           getSemanticLocation(op));
        }
        if (isa<sim::ClassHandleType>(input->getType()))
          return convertRecursiveBitstream(
              *input, *target, targetScalar, getSemanticLocation(op),
              sim::has<sim::metadata::ClassBitstreamAllowHiddenRoot>(op));
        if (isa<sim::UnpackedArrayType, sim::UnpackedStructType>(
                input->getType())) {
          if (sim::getFixedBitStreamPlan(input->getType()))
            return convertFixedAggregateBitstream(*input, *target, targetScalar,
                                                  getSemanticLocation(op));
          return convertRecursiveBitstream(*input, *target, targetScalar,
                                           getSemanticLocation(op));
        }
      }
    }
    bool sourceSigned =
        extendsSign(op) || fillsWidened(children.front(), *target);
    return convert(*input, *target, sourceSigned, getSemanticLocation(op),
                   isSignedNode(op));
  }
  if (isa<semantic::SVCopyClassExpressionOp>(op)) {
    SmallVector<Operation *> children = getChildren(op);
    if (children.size() != 1) {
      unsupported(op) << " (class copy arity)";
      return failure();
    }
    FailureOr<Value> source = lowerExpression(children.front());
    FailureOr<Type> resultType = getNormalizedSemanticType(op);
    if (failed(source) || failed(resultType) ||
        !isa<sim::ClassHandleType>(*resultType))
      return failure();
    FailureOr<Value> converted =
        convert(*source, *resultType, false, getSemanticLocation(op));
    if (failed(converted))
      return failure();
    // IEEE 1800-2023 8.12 copies the RNG, modes and cyclic histories along
    // with the properties. A shallow copy must not seed a fresh stream.
    Value copy = sim::SimClassCopyOp::create(
                     builder, getSemanticLocation(op), *resultType,
                     function.getBody().front().getArgument(0), *converted)
                     .getResult();
    return copy;
  }
  if (isa<semantic::SVConcatenationExpressionOp>(op))
    return lowerConcatenation(op);
  if (isa<semantic::SVReplicationExpressionOp>(op))
    return lowerReplication(op);
  if (auto streaming =
          dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(op))
    return lowerStreaming(streaming);
  if (auto member = dyn_cast<semantic::SVMemberAccessExpressionOp>(op))
    return watchWholeContainerRead(op, lowerMember(member, lvalue), lvalue);
  if (auto tagged = dyn_cast<semantic::SVTaggedUnionExpressionOp>(op))
    return lowerTaggedUnion(tagged);
  if (isa<semantic::SVSimpleAssignmentPatternExpressionOp,
          semantic::SVStructuredAssignmentPatternExpressionOp,
          semantic::SVReplicatedAssignmentPatternExpressionOp>(op))
    return lowerAssignmentPattern(op, lvalue);
  if (isa<semantic::SVNewArrayExpressionOp>(op))
    return lowerNewArray(op);
  if (isa<semantic::SVRangeSelectExpressionOp,
          semantic::SVElementSelectExpressionOp>(op))
    return watchWholeContainerRead(op, lowerSelection(op, lvalue), lvalue);
  if (isa<semantic::SVAssignmentExpressionOp, semantic::SVUnaryExpressionOp>(
          op)) {
    auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(op);
    auto lower = [&] {
      return assignment ? lowerAssignment(assignment)
                        : lowerUnary(cast<semantic::SVUnaryExpressionOp>(op));
    };
    // A read-modify-write can use the selected field reference directly
    // for both operations (11.4.1, 11.4.2). A suspended assignment keeps
    // the common argument reference across the suspension.
    bool update =
        assignment
            ? assignment.getOperatorKind() && !assignment.getHasTimingControl()
            : isIncrementOrDecrement(
                  cast<semantic::SVUnaryExpressionOp>(op).getOperatorKind());
    if (update) {
      auto children = getChildren(op);
      if (!children.empty()) {
        Operation *field = children.front();
        while (isa<semantic::SVElementSelectExpressionOp,
                   semantic::SVRangeSelectExpressionOp,
                   semantic::SVMemberAccessExpressionOp>(field)) {
          if (isa<semantic::SVMemberAccessExpressionOp>(field) &&
              (sim::has<sim::metadata::ClassField>(field) ||
               sim::has<sim::metadata::StaticClassProperty>(field))) {
            if (auto path = matchVirtualInterfaceObject(field)) {
              auto type = getNormalizedSemanticType(op);
              if (failed(type))
                return failure();
              return projectInterfaceObject(
                  *path, *type, true, [&](Value reference) {
                    lvalueExpressionCaptures[field] = reference;
                    auto result = lower();
                    lvalueExpressionCaptures.erase(field);
                    return result;
                  });
            }
          }
          auto inner = getChildren(field);
          if (inner.empty())
            break;
          field = inner.front();
        }
      }
    }
    return lower();
  }
  if (auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(op))
    return lowerBinary(binary);
  if (auto conditional = dyn_cast<semantic::SVConditionalExpressionOp>(op))
    return lowerConditionalExpression(conditional);
  if (auto inside = dyn_cast<semantic::SVInsideExpressionOp>(op))
    return lowerInside(inside);
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op))
    return lowerCall(call);
  if (auto construct = dyn_cast<semantic::SVNewCovergroupExpressionOp>(op))
    return lowerNewCovergroup(construct);
  if (auto construct = dyn_cast<semantic::SVNewClassExpressionOp>(op))
    return lowerNewClass(construct);

  unsupported(op);
  return failure();
}

//===----------------------------------------------------------------------===//
// Statements
//===----------------------------------------------------------------------===//

LogicalResult UnitLowering::lowerSequence(ArrayRef<Operation *> operations) {
  for (Operation *op : operations)
    if (failed(lowerStatement(op)))
      return failure();
  return success();
}

FailureOr<SmallVector<Value, 3>>
UnitLowering::loadDelayCells(DenseI64ArrayAttr cells, Location location) {
  auto arguments = sim::getDelayCellArguments(function, cells);
  Type i64 = builder.getI64Type();
  if (failed(arguments) || arguments->size() != cells.asArrayRef().size() ||
      llvm::any_of(*arguments, [&](BlockArgument argument) {
        auto type = dyn_cast<sim::RefType>(argument.getType());
        return !type || type.getElementType() != i64;
      }))
    return function.emitError("delay cells are not captured i64 storage");
  SmallVector<Value, 3> loaded;
  for (BlockArgument argument : *arguments)
    loaded.push_back(
        sim::SimRefLoadOp::create(builder, location, i64, argument));
  return loaded;
}

FailureOr<std::array<Value, 3>>
UnitLowering::loadPropagationDelayCells(DenseI64ArrayAttr cells,
                                        Location location) {
  if (cells.size() != 3)
    return function.emitError(
        "a propagation delay bank needs rise, fall and turn-off cells");
  FailureOr<SmallVector<Value, 3>> ticks = loadDelayCells(cells, location);
  if (failed(ticks))
    return failure();
  // The cells hold design-precision ticks, the unit of a time.
  Type time = sim::TimeType::get(function.getContext());
  std::array<Value, 3> delays;
  for (auto [delay, tick] : llvm::zip(delays, *ticks))
    delay = sim::SimTimeScaleOp::create(builder, location, time, tick,
                                        builder.getI64IntegerAttr(1),
                                        builder.getBoolAttr(false));
  return delays;
}

LogicalResult
UnitLowering::lowerPrimitive(StringRef name, ArrayRef<Operation *> operations,
                             Value previousUdpInputs, Value *nextUdpInputs,
                             Value previousUdpState, Value *nextUdpState) {
  Location location = function.getLoc();
  if (auto ids = sim::get<sim::metadata::MosTopologyIds>(function)) {
    bool complementary = name == "cmos" || name == "rcmos";
    if (ids.empty() || operations.size() != (complementary ? 4u : 3u))
      return emitError(location)
             << "strength-forwarding MOS primitive has malformed topology";
    auto lowerControl = [&](Operation *operation) -> FailureOr<Value> {
      FailureOr<Value> lowered = lowerExpression(operation);
      if (failed(lowered))
        return failure();
      Location controlLocation = getSemanticLocation(operation);
      FailureOr<Value> scalar = toPackedScalar(*lowered, controlLocation);
      if (failed(scalar))
        return failure();
      FailureOr<Value> logic = toLogic(*scalar, controlLocation);
      if (failed(logic))
        return failure();
      return convert(*logic, sim::LogicType::get(function.getContext(), 1),
                     isSignedNode(operation), controlLocation);
    };
    FailureOr<Value> nControl = lowerControl(operations[2]);
    if (failed(nControl))
      return failure();
    Value activeHigh = *nControl;
    if (complementary) {
      FailureOr<Value> pControl = lowerControl(operations[3]);
      if (failed(pControl))
        return failure();
      Value invertedP =
          sim::SimLogicUnaryOp::create(builder, location, pControl->getType(),
                                       sim::UnaryKind::BitNot, *pControl);
      activeHigh = sim::SimLogicBinaryOp::create(
          builder, location, activeHigh.getType(), sim::BinaryKind::Or,
          activeHigh, invertedP);
    } else if (name == "pmos" || name == "rpmos") {
      activeHigh =
          sim::SimLogicUnaryOp::create(builder, location, activeHigh.getType(),
                                       sim::UnaryKind::BitNot, activeHigh);
    }
    auto delays = sim::get<sim::metadata::PropagationDelays>(function);
    bool delayed =
        delays && llvm::any_of(delays.asArrayRef(),
                               [](int64_t value) { return value != 0; });
    if (runtimePropagationControl || delayed) {
      std::array<Value, 3> effective;
      if (runtimePropagationControl) {
        // The switch samples its attached expression at each new output
        // transition, from data or control (28.7, 28.9, 28.16).
        Value zero = sim::SimTimeConstantOp::create(
            builder, location, sim::TimeType::get(function.getContext()),
            builder.getI64IntegerAttr(0));
        effective.fill(zero);
      } else {
        if (delays.empty() || delays.size() > 3)
          return function.emitError(
              "MOS/CMOS propagation delay must contain one to three values");
        auto ticks = timing::expandGateDelays(delays.asArrayRef().data(),
                                               delays.size());
        for (auto [value, tick] : llvm::zip(effective, ticks))
          value = sim::SimTimeConstantOp::create(
              builder, location, sim::TimeType::get(function.getContext()),
              builder.getI64IntegerAttr(tick));
      }
      for (int64_t id : ids.asArrayRef())
        sim::SimMosDriveDelayedOp::create(builder, location, activeHigh,
                                          effective[0], effective[1], effective[2],
                                          id);
    } else {
      for (int64_t id : ids.asArrayRef())
        sim::SimPassSwitchControlOp::create(builder, location, activeHigh, id);
    }
    return success();
  }
  if (name == "tranif0" || name == "tranif1" || name == "rtranif0" ||
      name == "rtranif1") {
    if (operations.size() != 3)
      return emitError(location) << "primitive '" << name
                                 << "' requires two terminals and one control";
    auto ids = sim::get<sim::metadata::PassSwitchIds>(function);
    if (!ids || ids.empty())
      return emitError(location)
             << "controlled pass primitive has no frozen topology IDs";
    FailureOr<Value> lowered = lowerExpression(operations[2]);
    if (failed(lowered))
      return failure();
    Location controlLocation = getSemanticLocation(operations[2]);
    FailureOr<Value> scalar = toPackedScalar(*lowered, controlLocation);
    if (failed(scalar))
      return failure();
    FailureOr<Value> control = toLogic(*scalar, controlLocation);
    if (failed(control))
      return failure();
    Type controlType = sim::LogicType::get(function.getContext(), 1);
    FailureOr<Value> converted = convert(
        *control, controlType, isSignedNode(operations[2]), controlLocation);
    if (failed(converted))
      return failure();
    Value activeHigh = *converted;
    if (name.ends_with("0"))
      activeHigh = sim::SimLogicUnaryOp::create(
          builder, location, controlType, sim::UnaryKind::BitNot, activeHigh);
    auto delays = sim::get<sim::metadata::PropagationDelays>(function);
    if (runtimePropagationControl || delays) {
      std::array<Value, 3> effective;
      if (runtimePropagationControl) {
        auto dynamic = lowerRuntimePropagationDelays(/*limit=*/2);
        if (failed(dynamic))
          return failure();
        effective = *dynamic;
      } else {
        if (delays.empty() || delays.size() > 2)
          return function.emitError(
              "controlled pass-switch delay must contain one or two values");
        ArrayRef<int64_t> values = delays.asArrayRef();
        int64_t turnOn = values[0];
        int64_t turnOff = values.size() == 1 ? turnOn : values[1];
        std::array<int64_t, 3> ticks{turnOn, turnOff, std::min(turnOn, turnOff)};
        for (auto [value, tick] : llvm::zip(effective, ticks))
          value = sim::SimTimeConstantOp::create(
              builder, location, sim::TimeType::get(function.getContext()),
              builder.getI64IntegerAttr(tick));
      }
      for (int64_t id : ids.asArrayRef())
        sim::SimPassSwitchControlDelayedOp::create(
            builder, location, activeHigh, effective[0], effective[1],
            effective[2], id);
    } else {
      for (int64_t id : ids.asArrayRef())
        sim::SimPassSwitchControlOp::create(builder, location, activeHigh, id);
    }
    return success();
  }
  SmallVector<Operation *> outputs;
  size_t inputStart = 0;
  while (inputStart < operations.size()) {
    auto assignment =
        dyn_cast<semantic::SVAssignmentExpressionOp>(operations[inputStart]);
    if (!assignment)
      break;
    SmallVector<Operation *> children = getChildren(assignment);
    if (children.empty())
      return emitError(getSemanticLocation(assignment))
             << "primitive output has no assignment lvalue";
    outputs.push_back(children.front());
    ++inputStart;
  }
  if (outputs.empty())
    return emitError(location) << "primitive has no output";

  bool multipleOutputs = name == "buf" || name == "not";
  if (!multipleOutputs && outputs.size() != 1)
    return emitError(location)
           << "primitive '" << name << "' requires exactly one output";
  ArrayRef<Operation *> inputs = operations.drop_front(inputStart);
  FailureOr<Type> outputType = getNormalizedSemanticType(outputs.front());
  if (failed(outputType))
    return failure();
  Type scalarType = sim::getPackedScalarType(*outputType);
  auto width = scalarType ? sim::getPackedWidth(scalarType) : std::nullopt;
  if (!width)
    return emitError(location)
           << "primitive output is not packed integral data";
  auto logicType = sim::LogicType::get(function.getContext(), *width);

  auto lowerInput = [&](Operation *input,
                        Type target = Type{}) -> FailureOr<Value> {
    FailureOr<Value> lowered = lowerExpression(input);
    if (failed(lowered))
      return failure();
    FailureOr<Value> converted =
        convert(*lowered, target ? target : *outputType, isSignedNode(input),
                getSemanticLocation(input));
    if (failed(converted))
      return failure();
    FailureOr<Value> scalar =
        toPackedScalar(*converted, getSemanticLocation(input));
    if (failed(scalar))
      return failure();
    return toLogic(*scalar, getSemanticLocation(input));
  };

  // The truth tables of IEEE 1800-2017 28.4 and 28.5 give a gate the same
  // output for a z input as for an x one. Gates that compute a result observe
  // that through their own tables, but a gate that passes its data input has to
  // normalize it, and conjunction with all ones is exactly that table.
  auto normalizeGateInput = [&](Value input) -> Value {
    auto type = cast<sim::LogicType>(input.getType());
    auto planeType = IntegerType::get(function.getContext(), type.getWidth());
    Value ones = sim::SimLogicConstantOp::create(
        builder, location, type,
        builder.getIntegerAttr(planeType, APInt::getAllOnes(type.getWidth())),
        builder.getIntegerAttr(planeType, 0));
    return sim::SimLogicBinaryOp::create(builder, location, type,
                                         sim::BinaryKind::And, input, ones);
  };

  Value result;
  std::optional<std::array<Value, 2>> strengthResults;
  if (auto udp = sim::get<sim::metadata::UdpMetadata>(function)) {
    ArrayAttr portNames = udp.getPorts();
    if (udp.getName().getValue() != name || portNames.size() < 2)
      return function.emitError("malformed frozen UDP declaration metadata");
    bool isSequential = udp.getSequential();
    ArrayRef<int64_t> directions = udp.getPortDirections().asArrayRef();
    int64_t expectedOutputDirection = isSequential ? 2 : 1;
    if (directions.front() != expectedOutputDirection ||
        !llvm::all_of(directions.drop_front(),
                      [](int64_t direction) { return direction == 0; }) ||
        !llvm::all_of(portNames.getAsRange<StringAttr>(),
                      [](StringAttr name) { return !name.getValue().empty(); }))
      return function.emitError(
          "UDP ports must be one output followed by inputs");
    if (outputs.size() != 1 || logicType.getWidth() != 1)
      return function.emitError("UDP requires one scalar four-state output");
    unsigned inputCount = portNames.size() - 1;
    if (inputs.size() != inputCount)
      return function.emitError(
          "UDP connection count does not match its ports");

    SmallVector<Value> loweredInputs;
    loweredInputs.reserve(inputs.size());
    Type inputType = sim::LogicType::get(function.getContext(), 1);
    for (Operation *input : inputs) {
      FailureOr<Value> lowered = lowerInput(input, inputType);
      if (failed(lowered))
        return failure();
      loweredInputs.push_back(*lowered);
    }
    auto packedType = sim::LogicType::get(function.getContext(), inputCount);
    Value packed = loweredInputs.size() == 1
                       ? loweredInputs.front()
                       : Value(sim::SimLogicConcatOp::create(
                             builder, location, packedType, loweredInputs));
    auto packedPlaneType = IntegerType::get(function.getContext(), inputCount);
    APInt allBits = APInt::getAllOnes(inputCount);
    APInt noBits = APInt::getZero(inputCount);
    auto packedConstant = [&](const APInt &data,
                              const APInt &unknown) -> Value {
      return sim::SimLogicConstantOp::create(
          builder, location, packedType,
          builder.getIntegerAttr(packedPlaneType, data),
          builder.getIntegerAttr(packedPlaneType, unknown));
    };
    Value allOnes = packedConstant(allBits, noBits);
    // IEEE 1800-2017 29.4 and 29.6: Z on a UDP input is observed as X.
    Value normalized = sim::SimLogicBinaryOp::create(
        builder, location, packedType, sim::BinaryKind::And, packed, allOnes);
    if (nextUdpInputs)
      *nextUdpInputs = normalized;

    auto scalarPlaneType = IntegerType::get(function.getContext(), 1);
    auto scalarConstant = [&](char value) -> Value {
      APInt data(1, value == '1' || value == 'z');
      APInt unknown(1, value == 'x' || value == 'z');
      return sim::SimLogicConstantOp::create(
          builder, location, logicType,
          builder.getIntegerAttr(scalarPlaneType, data),
          builder.getIntegerAttr(scalarPlaneType, unknown));
    };
    Value outputZero = scalarConstant('0');
    Value outputOne = scalarConstant('1');
    Value outputX = scalarConstant('x');
    Value currentState;
    if (isSequential) {
      if (!previousUdpInputs || previousUdpInputs.getType() != packedType ||
          !nextUdpInputs)
        return function.emitError(
            "sequential UDP has no persistent previous-input state");
      auto atInitializer = [&](auto emit) {
        OpBuilder::InsertionGuard guard(builder);
        Block *loop = cast<BlockArgument>(previousUdpInputs).getOwner();
        builder.setInsertionPoint(
            loop->getSinglePredecessor()->getTerminator());
        return emit();
      };
      auto capture = [&] { return captureLValue(outputs.front(), location); };
      bool integerOutput = isa<IntegerType>(scalarType);
      FailureOr<CapturedLValue> output =
          integerOutput || previousUdpState ? atInitializer(capture)
                                            : capture();
      if (failed(output) || output->kind != CapturedLValue::Kind::Reference ||
          !isa<sim::DriverType>(output->reference.getType()))
        return function.emitError(
            "sequential UDP output is not a first-class net driver");
      Type driverElement =
          cast<sim::DriverType>(output->reference.getType()).getElementType();
      Value rawState;
      if (!previousUdpState) {
        rawState = sim::SimDriverReadOp::create(
            builder, location, driverElement, output->reference);
        if (sim::isAggregateType(driverElement))
          rawState = sim::SimPackedFlattenOp::create(builder, location,
                                                     scalarType, rawState);
      }
      auto publishInitial = [&](Value value) -> Operation * {
        if (sim::isAggregateType(driverElement))
          value = sim::SimPackedUnflattenOp::create(builder, location,
                                                    driverElement, value);
        if (drivesDelayedNet(output->reference))
          return sim::SimDriverDriveDelayedNetOp::create(
              builder, location, output->reference, value,
              builder.getBoolAttr(false));
        return sim::SimDriverDriveChangedOp::create(builder, location,
                                                    output->reference, value);
      };
      ParsedConstant initial{APInt(1, 0), APInt(1, 1)};
      if (StringAttr spelling = udp.getInitValue()) {
        FailureOr<ParsedConstant> parsed =
            parseSVInteger(spelling.getValue(), 1, location);
        if (failed(parsed))
          return failure();
        if (!(parsed->value & parsed->unknown).isZero())
          return function.emitError(
              "sequential UDP initial value must be 0, 1, or x");
        initial = *parsed;
      }
      if (integerOutput) {
        // Initialize the integer output before the first table lookup,
        // even for a delayed UDP.
        atInitializer([&] {
          Value value = arith::ConstantOp::create(
              builder, location,
              builder.getIntegerAttr(scalarType, initial.value));
          publishInitial(value);
        });
        currentState = previousUdpState
                           ? previousUdpState
                           : sim::SimLogicFromBitsOp::create(
                                 builder, location, logicType, rawState)
                                 .getResult();
      } else if (previousUdpState) {
        atInitializer([&] {
          Operation *initialize =
              publishInitial(cast<BlockArgument>(previousUdpState)
                                 .getOwner()
                                 ->getSinglePredecessor()
                                 ->getTerminator()
                                 ->getOperand(1));
          if (!initial.unknown.isZero())
            sim::mark<sim::metadata::InitialDriverX>(initialize);
        });
        currentState = previousUdpState;
      } else {
        Value initialState = sim::SimLogicConstantOp::create(
            builder, location, logicType,
            builder.getIntegerAttr(scalarPlaneType, initial.value),
            builder.getIntegerAttr(scalarPlaneType, initial.unknown));
        // Z marks an uninitialized driver: IEEE 1800-2023 29.7 permits
        // only 0, 1 and X as sequential UDP initial values.
        Value rawZ = scalarConstant('z');
        Value uninitialized = sim::SimLogicCompareOp::create(
            builder, location, builder.getI1Type(), sim::CompareKind::CaseEq,
            rawState, rawZ);
        currentState = arith::SelectOp::create(builder, location, uninitialized,
                                               initialState, rawState);
        // After initialization the selected value is the current drive,
        // so repeating this publication on later activations has no effect.
        Operation *initialize = publishInitial(currentState);
        if (!initial.unknown.isZero())
          sim::mark<sim::metadata::InitialDriverX>(initialize);
      }
    }

    Value knownTrue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    auto matchPattern = [&](Value value, ArrayRef<char> symbols,
                            Value &selfDifference) -> FailureOr<Value> {
      auto valueType = cast<sim::LogicType>(value.getType());
      unsigned width = valueType.getWidth();
      if (symbols.size() != width)
        return failure();
      auto planeType = IntegerType::get(function.getContext(), width);
      APInt exactMask(width, 0);
      APInt knownMask(width, 0);
      APInt patternData(width, 0);
      APInt patternUnknown(width, 0);
      for (auto [index, symbol] : llvm::enumerate(symbols)) {
        unsigned bit = width - 1 - index;
        switch (symbol) {
        case '0':
          exactMask.setBit(bit);
          break;
        case '1':
          exactMask.setBit(bit);
          patternData.setBit(bit);
          break;
        case 'x':
          exactMask.setBit(bit);
          patternUnknown.setBit(bit);
          break;
        case 'b':
          knownMask.setBit(bit);
          break;
        case '?':
          break;
        default:
          return failure();
        }
      }
      auto constant = [&](const APInt &data, const APInt &unknown) -> Value {
        return sim::SimLogicConstantOp::create(
            builder, location, valueType,
            builder.getIntegerAttr(planeType, data),
            builder.getIntegerAttr(planeType, unknown));
      };
      Value matches = knownTrue;
      if (!exactMask.isZero()) {
        Value mask = constant(exactMask, APInt::getZero(width));
        Value masked = sim::SimLogicBinaryOp::create(
            builder, location, valueType, sim::BinaryKind::And, value, mask);
        Value pattern = constant(patternData, patternUnknown);
        matches = sim::SimLogicCompareOp::create(
            builder, location, builder.getI1Type(), sim::CompareKind::CaseEq,
            masked, pattern);
      }
      if (!knownMask.isZero()) {
        if (!selfDifference)
          selfDifference = sim::SimLogicBinaryOp::create(
              builder, location, valueType, sim::BinaryKind::Xor, value, value);
        Value mask = constant(knownMask, APInt::getZero(width));
        Value maskedDifference = sim::SimLogicBinaryOp::create(
            builder, location, valueType, sim::BinaryKind::And, selfDifference,
            mask);
        Value known = sim::SimLogicCompareOp::create(
            builder, location, builder.getI1Type(), sim::CompareKind::CaseEq,
            maskedDifference,
            constant(APInt::getZero(width), APInt::getZero(width)));
        matches = exactMask.isZero() ? known
                                     : Value(arith::AndIOp::create(
                                           builder, location, matches, known));
      }
      return matches;
    };

    Value currentWord = normalized;
    if (isSequential) {
      auto stateType =
          sim::LogicType::get(function.getContext(), inputCount + 1);
      currentWord = sim::SimLogicConcatOp::create(
          builder, location, stateType, ValueRange{normalized, currentState});
    }
    if (isSequential) {
      Value inputChanged = sim::SimLogicCompareOp::create(
          builder, location, builder.getI1Type(), sim::CompareKind::CaseNe,
          previousUdpInputs, normalized);
      result = arith::SelectOp::create(builder, location, inputChanged, outputX,
                                       currentState);
    } else {
      result = outputX;
    }
    struct CompiledUdpRow {
      Value matches;
      Value output;
      bool edge;
    };
    SmallVector<CompiledUdpRow> compiledRows;
    Value currentDifference;
    Value previousDifference;
    Value edgeCurrentDifference;
    bool sawEdge = false;
    for (auto tableRow :
         llvm::reverse(udp.getRows().getAsRange<sim::UdpRowAttr>())) {
      char state = tableRow.getState().empty()
                       ? '\0'
                       : tableRow.getState().getValue().front();
      char output = tableRow.getOutput().getValue().front();
      bool rowHasEdge = tableRow.getEdge();
      if ((isSequential ? (state != '0' && state != '1' && state != 'x' &&
                           state != '?' && state != 'b')
                        : state != '\0') ||
          (output != '0' && output != '1' && output != 'x' &&
           (isSequential ? output != '-' : true)))
        return function.emitError("malformed UDP table row");

      enum class EdgeKind {
        None,
        Explicit,
        Rise,
        Fall,
        Positive,
        Negative,
        Any
      };
      EdgeKind edgeKind = EdgeKind::None;
      unsigned edgeInput = 0;
      SmallVector<char> currentSymbols;
      SmallVector<char> previousSymbols(inputCount, '?');
      StringRef text = tableRow.getInputs().getValue();
      for (size_t cursor = 0; cursor < text.size();) {
        if (currentSymbols.size() >= inputCount)
          return function.emitError("malformed UDP input row encoding");
        char symbol = text[cursor++];
        if (symbol == '(') {
          if (edgeKind != EdgeKind::None || cursor + 2 >= text.size() ||
              text[cursor + 2] != ')')
            return function.emitError("malformed UDP edge row encoding");
          char previous = text[cursor];
          char current = text[cursor + 1];
          auto validLevel = [](char value) {
            return value == '0' || value == '1' || value == 'x' ||
                   value == '?' || value == 'b';
          };
          if (!validLevel(previous) || !validLevel(current))
            return function.emitError("malformed UDP edge endpoint");
          cursor += 3;
          edgeKind = EdgeKind::Explicit;
          edgeInput = currentSymbols.size();
          previousSymbols[edgeInput] = previous;
          currentSymbols.push_back(current);
          continue;
        }
        EdgeKind parsedEdge = symbol == 'r'   ? EdgeKind::Rise
                              : symbol == 'f' ? EdgeKind::Fall
                              : symbol == 'p' ? EdgeKind::Positive
                              : symbol == 'n' ? EdgeKind::Negative
                              : symbol == '*' ? EdgeKind::Any
                                              : EdgeKind::None;
        if (parsedEdge != EdgeKind::None) {
          if (edgeKind != EdgeKind::None)
            return function.emitError("UDP row contains multiple edges");
          edgeKind = parsedEdge;
          edgeInput = currentSymbols.size();
          currentSymbols.push_back('?');
          continue;
        }
        if (symbol != '0' && symbol != '1' && symbol != 'x' && symbol != '?' &&
            symbol != 'b')
          return function.emitError("invalid symbol in frozen UDP table");
        currentSymbols.push_back(symbol);
      }
      if (currentSymbols.size() != inputCount ||
          rowHasEdge != (edgeKind != EdgeKind::None))
        return function.emitError("malformed UDP table edge metadata");
      sawEdge |= rowHasEdge;
      if (isSequential)
        currentSymbols.push_back(state);
      FailureOr<Value> base =
          matchPattern(currentWord, currentSymbols, currentDifference);
      if (failed(base))
        return function.emitError("malformed UDP current-state pattern");
      Value matches = *base;
      if (edgeKind == EdgeKind::Explicit) {
        FailureOr<Value> previous = matchPattern(
            previousUdpInputs, previousSymbols, previousDifference);
        if (failed(previous))
          return function.emitError("malformed UDP previous-input pattern");
        matches = arith::AndIOp::create(builder, location, matches, *previous);
        // Parenthesized endpoints denote a transition, even when either
        // endpoint is a set-valued `?` or `b`.  Match the two level sets
        // directly, then remove their unchanged intersection.
        APInt edgeMask(inputCount, 0);
        edgeMask.setBit(inputCount - 1 - edgeInput);
        Value mask = packedConstant(edgeMask, noBits);
        Value oldBit = sim::SimLogicBinaryOp::create(
            builder, location, packedType, sim::BinaryKind::And,
            previousUdpInputs, mask);
        Value newBit = sim::SimLogicBinaryOp::create(
            builder, location, packedType, sim::BinaryKind::And, normalized,
            mask);
        Value changed = sim::SimLogicCompareOp::create(
            builder, location, builder.getI1Type(), sim::CompareKind::CaseNe,
            oldBit, newBit);
        matches = arith::AndIOp::create(builder, location, matches, changed);
      } else if (edgeKind != EdgeKind::None) {
        auto matchPair = [&](char previous, char current) -> FailureOr<Value> {
          SmallVector<char> previousPattern(inputCount, '?');
          SmallVector<char> currentPattern(inputCount, '?');
          previousPattern[edgeInput] = previous;
          currentPattern[edgeInput] = current;
          FailureOr<Value> previousMatch = matchPattern(
              previousUdpInputs, previousPattern, previousDifference);
          FailureOr<Value> currentMatch =
              matchPattern(normalized, currentPattern, edgeCurrentDifference);
          if (failed(previousMatch) || failed(currentMatch))
            return failure();
          return arith::AndIOp::create(builder, location, *previousMatch,
                                       *currentMatch)
              .getResult();
        };
        Value edgeMatches;
        auto includePair = [&](char previous, char current) -> LogicalResult {
          FailureOr<Value> pair = matchPair(previous, current);
          if (failed(pair))
            return failure();
          edgeMatches = edgeMatches
                            ? Value(arith::OrIOp::create(builder, location,
                                                         edgeMatches, *pair))
                            : *pair;
          return success();
        };
        if (edgeKind == EdgeKind::Any) {
          APInt edgeMask(inputCount, 0);
          edgeMask.setBit(inputCount - 1 - edgeInput);
          Value mask = packedConstant(edgeMask, noBits);
          Value previous = sim::SimLogicBinaryOp::create(
              builder, location, packedType, sim::BinaryKind::And,
              previousUdpInputs, mask);
          Value current = sim::SimLogicBinaryOp::create(
              builder, location, packedType, sim::BinaryKind::And, normalized,
              mask);
          edgeMatches = sim::SimLogicCompareOp::create(
              builder, location, builder.getI1Type(), sim::CompareKind::CaseNe,
              previous, current);
        } else {
          if (edgeKind == EdgeKind::Rise || edgeKind == EdgeKind::Positive)
            if (failed(includePair('0', '1')))
              return failure();
          if (edgeKind == EdgeKind::Fall || edgeKind == EdgeKind::Negative)
            if (failed(includePair('1', '0')))
              return failure();
          if (edgeKind == EdgeKind::Positive) {
            if (failed(includePair('0', 'x')) || failed(includePair('x', '1')))
              return failure();
          }
          if (edgeKind == EdgeKind::Negative) {
            if (failed(includePair('1', 'x')) || failed(includePair('x', '0')))
              return failure();
          }
        }
        if (!edgeMatches)
          return function.emitError("malformed UDP symbolic edge");
        matches =
            arith::AndIOp::create(builder, location, matches, edgeMatches);
      }
      Value rowOutput = output == '0'   ? outputZero
                        : output == '1' ? outputOne
                        : output == 'x' ? outputX
                                        : currentState;
      compiledRows.push_back({matches, rowOutput, rowHasEdge});
    }
    if (udp.getEdgeSensitive() != sawEdge)
      return function.emitError("malformed UDP declaration edge metadata");
    // Rows were compiled from last to first. Apply edge rows in that order so
    // earlier source rows win within the edge class, then apply all level rows
    // the same way. IEEE 1800-2017 29.9 gives an applicable level-sensitive
    // row priority over every edge-sensitive row regardless of source order.
    for (bool edge : {true, false})
      for (const CompiledUdpRow &row : compiledRows)
        if (row.edge == edge)
          result = arith::SelectOp::create(builder, location, row.matches,
                                           row.output, result);
    if (nextUdpState)
      *nextUdpState = result;
    // This compile-time inventory is deliberately absent from the finalized
    // hot function; only the compact lookup SSA above survives downstream.
    sim::remove<sim::metadata::UdpMetadata>(function);
  } else if (name == "pullup" || name == "pulldown") {
    if (!inputs.empty())
      return emitError(location)
             << "primitive '" << name << "' requires no inputs";
    // IEEE 1800-2017 28.10: pull sources continuously drive their sole
    // terminal with 1 or 0. Their default pull strength, and any explicit
    // strength for the driven polarity, are properties of the driver
    // declaration prepared by PrepareNetTopology rather than of logic<N>.
    auto planeType =
        IntegerType::get(function.getContext(), logicType.getWidth());
    APInt bits = name == "pullup" ? APInt::getAllOnes(logicType.getWidth())
                                  : APInt::getZero(logicType.getWidth());
    result = sim::SimLogicConstantOp::create(
        builder, location, logicType, builder.getIntegerAttr(planeType, bits),
        builder.getIntegerAttr(planeType,
                               APInt::getZero(logicType.getWidth())));
  } else if (name == "and" || name == "nand" || name == "or" || name == "nor" ||
             name == "xor" || name == "xnor") {
    if (inputs.empty())
      return emitError(location)
             << "primitive '" << name << "' requires at least one input";
    FailureOr<Value> first = lowerInput(inputs.front());
    if (failed(first))
      return failure();
    result = *first;
    sim::BinaryKind kind =
        (name == "and" || name == "nand") ? sim::BinaryKind::And
        : (name == "or" || name == "nor") ? sim::BinaryKind::Or
                                          : sim::BinaryKind::Xor;
    for (Operation *input : inputs.drop_front()) {
      FailureOr<Value> next = lowerInput(input);
      if (failed(next))
        return failure();
      result = sim::SimLogicBinaryOp::create(builder, location, logicType, kind,
                                             result, *next);
    }
    if (name == "nand" || name == "nor" || name == "xnor")
      result = sim::SimLogicUnaryOp::create(builder, location, logicType,
                                            sim::UnaryKind::BitNot, result);
  } else if (name == "buf" || name == "not") {
    if (inputs.size() != 1)
      return emitError(location)
             << "primitive '" << name << "' requires exactly one input";
    FailureOr<Value> input = lowerInput(inputs.front());
    if (failed(input))
      return failure();
    result =
        name == "not"
            ? Value(sim::SimLogicUnaryOp::create(
                  builder, location, logicType, sim::UnaryKind::BitNot, *input))
            : normalizeGateInput(*input);
  } else if (name == "nmos" || name == "pmos" || name == "cmos" ||
             name == "rnmos" || name == "rpmos" || name == "rcmos") {
    bool complementary = name == "cmos" || name == "rcmos";
    if (inputs.size() != (complementary ? 3u : 2u))
      return emitError(location)
             << "primitive '" << name << "' requires data and "
             << (complementary ? "two control inputs" : "one control input");
    FailureOr<Value> data = lowerInput(inputs[0]);
    FailureOr<Value> control =
        lowerInput(inputs[1], sim::LogicType::get(function.getContext(), 1));
    if (failed(data) || failed(control))
      return failure();
    Value controlValue = *control;
    if (complementary) {
      FailureOr<Value> pControl =
          lowerInput(inputs[2], sim::LogicType::get(function.getContext(), 1));
      if (failed(pControl))
        return failure();
      Value invertedP =
          sim::SimLogicUnaryOp::create(builder, location, pControl->getType(),
                                       sim::UnaryKind::BitNot, *pControl);
      controlValue = sim::SimLogicBinaryOp::create(
          builder, location, controlValue.getType(), sim::BinaryKind::Or,
          controlValue, invertedP);
    }
    Value driven = *data;
    auto planeType =
        IntegerType::get(function.getContext(), logicType.getWidth());
    APInt highZ = APInt::getAllOnes(logicType.getWidth());
    Value disabled = sim::SimLogicConstantOp::create(
        builder, location, logicType, builder.getIntegerAttr(planeType, highZ),
        builder.getIntegerAttr(planeType, highZ));
    Value zero = sim::SimLogicConstantOp::create(
        builder, location, logicType,
        builder.getIntegerAttr(planeType, APInt::getZero(logicType.getWidth())),
        builder.getIntegerAttr(planeType,
                               APInt::getZero(logicType.getWidth())));
    Value one = sim::SimLogicConstantOp::create(
        builder, location, logicType,
        builder.getIntegerAttr(planeType,
                               APInt::getAllOnes(logicType.getWidth())),
        builder.getIntegerAttr(planeType,
                               APInt::getZero(logicType.getWidth())));
    bool activeHigh = complementary || name == "nmos" || name == "rnmos";
    // MOS source terminals preserve Z. Keep the ordinary four-state result
    // for logical transition and delay selection; the banks below retain its
    // exact L/H strength range.
    result =
        activeHigh
            ? Value(sim::SimLogicMuxOp::create(builder, location, logicType,
                                               controlValue, driven, disabled))
            : Value(sim::SimLogicMuxOp::create(builder, location, logicType,
                                               controlValue, disabled, driven));

    // An uncertain MOS control contributes either the source value or Z.
    // Preserve that L/H strength range with the same polarity-bank encoding
    // used by conditional gates. Unlike a logic gate, a MOS source of Z stays
    // exactly Z, so override the range with Z for that case. Direct polarity
    // enables avoid applying the conditional-operator Z/Z-to-X rule to the
    // bank that remains inactive under an uncertain control.
    Value enabledControl = activeHigh
                               ? controlValue
                               : Value(sim::SimLogicUnaryOp::create(
                                     builder, location, controlValue.getType(),
                                     sim::UnaryKind::BitNot, controlValue));
    Value invertedDriven = sim::SimLogicUnaryOp::create(
        builder, location, logicType, sim::UnaryKind::BitNot, driven);
    Value lowEnable = sim::SimLogicBinaryOp::create(
        builder, location, logicType, sim::BinaryKind::And, invertedDriven,
        enabledControl);
    Value highEnable = sim::SimLogicBinaryOp::create(
        builder, location, logicType, sim::BinaryKind::And, driven,
        enabledControl);
    Value lowRange = sim::SimLogicMuxOp::create(builder, location, logicType,
                                                lowEnable, zero, disabled);
    Value highRange = sim::SimLogicMuxOp::create(builder, location, logicType,
                                                 highEnable, one, disabled);
    Value dataIsZ = sim::SimLogicCompareOp::create(
        builder, location, builder.getI1Type(), sim::CompareKind::CaseEq,
        driven, disabled);
    Value lowResult =
        arith::SelectOp::create(builder, location, dataIsZ, disabled, lowRange);
    Value highResult = arith::SelectOp::create(builder, location, dataIsZ,
                                               disabled, highRange);
    strengthResults = std::array<Value, 2>{lowResult, highResult};
  } else if (name == "bufif0" || name == "bufif1" || name == "notif0" ||
             name == "notif1") {
    if (inputs.size() != 2)
      return emitError(location)
             << "primitive '" << name << "' requires data and control inputs";
    FailureOr<Value> data = lowerInput(inputs[0]);
    FailureOr<Value> control =
        lowerInput(inputs[1], sim::LogicType::get(function.getContext(), 1));
    if (failed(data) || failed(control))
      return failure();
    Value driven =
        name.starts_with("not")
            ? Value(sim::SimLogicUnaryOp::create(builder, location, logicType,
                                                 sim::UnaryKind::BitNot, *data))
            : normalizeGateInput(*data);
    auto planeType =
        IntegerType::get(function.getContext(), logicType.getWidth());
    APInt highZ = APInt::getAllOnes(logicType.getWidth());
    Value disabled = sim::SimLogicConstantOp::create(
        builder, location, logicType, builder.getIntegerAttr(planeType, highZ),
        builder.getIntegerAttr(planeType, highZ));
    Value zero = sim::SimLogicConstantOp::create(
        builder, location, logicType, builder.getIntegerAttr(planeType, 0),
        builder.getIntegerAttr(planeType, 0));
    Value one = sim::SimLogicConstantOp::create(
        builder, location, logicType,
        builder.getIntegerAttr(planeType,
                               APInt::getAllOnes(logicType.getWidth())),
        builder.getIntegerAttr(planeType, 0));
    Value x = sim::SimLogicConstantOp::create(
        builder, location, logicType, builder.getIntegerAttr(planeType, 0),
        builder.getIntegerAttr(planeType,
                               APInt::getAllOnes(logicType.getWidth())));
    // IEEE 1800-2017 28.12.2 represents an uncertain conditional-gate output
    // as L or H, not ordinary x. Split the output into polarity-specific
    // drivers: the low bank has (strength0, highz1), and the high bank has
    // (highz0, strength1). Their ordinary four-state values therefore encode
    // L, H, and full x as exact strength ranges without extending logic<N>.
    // Form the polarity enables directly. Nesting ordinary conditional
    // operators would apply Table 11-20 twice, turning an inactive Z/Z bank
    // into X when the control is unknown instead of preserving the one-sided
    // L/H range required by 28.12.2. This also halves the number of expensive
    // four-state muxes in the hot primitive evaluator.
    bool activeHigh = name.ends_with("1");
    Value enabledControl = activeHigh
                               ? *control
                               : Value(sim::SimLogicUnaryOp::create(
                                     builder, location, control->getType(),
                                     sim::UnaryKind::BitNot, *control));
    Value invertedDriven = sim::SimLogicUnaryOp::create(
        builder, location, logicType, sim::UnaryKind::BitNot, driven);
    Value lowEnable = sim::SimLogicBinaryOp::create(
        builder, location, logicType, sim::BinaryKind::And, invertedDriven,
        enabledControl);
    Value highEnable = sim::SimLogicBinaryOp::create(
        builder, location, logicType, sim::BinaryKind::And, driven,
        enabledControl);
    Value lowResult = sim::SimLogicMuxOp::create(builder, location, logicType,
                                                 lowEnable, zero, disabled);
    Value highResult = sim::SimLogicMuxOp::create(builder, location, logicType,
                                                  highEnable, one, disabled);
    // Keep the ordinary four-state gate result alongside its two exact
    // strength ranges. IEEE 1800-2017 28.6 and 28.16 select propagation delay
    // from this logical transition: L and H use the x delay, not the delay of
    // either implementation bank.
    auto controlPlaneType = IntegerType::get(function.getContext(), 1);
    Value controlZero = sim::SimLogicConstantOp::create(
        builder, location, control->getType(),
        builder.getIntegerAttr(controlPlaneType, 0),
        builder.getIntegerAttr(controlPlaneType, 0));
    Value controlOne = sim::SimLogicConstantOp::create(
        builder, location, control->getType(),
        builder.getIntegerAttr(controlPlaneType, 1),
        builder.getIntegerAttr(controlPlaneType, 0));
    Value activeControl = activeHigh ? controlOne : controlZero;
    Value inactiveControl = activeHigh ? controlZero : controlOne;
    Value active = sim::SimLogicCompareOp::create(
        builder, location, builder.getI1Type(), sim::CompareKind::CaseEq,
        *control, activeControl);
    Value inactive = sim::SimLogicCompareOp::create(
        builder, location, builder.getI1Type(), sim::CompareKind::CaseEq,
        *control, inactiveControl);
    // A four-state mux would preserve Z when merging a driven 1 with Z,
    // encoding the H strength range as ordinary Z. Select with deterministic
    // case-equality predicates instead so every uncertain control becomes
    // canonical X for propagation-delay selection.
    result = arith::SelectOp::create(builder, location, active, driven, x);
    result =
        arith::SelectOp::create(builder, location, inactive, disabled, result);
    strengthResults = std::array<Value, 2>{lowResult, highResult};
  } else {
    return emitError(location)
           << "unsupported built-in primitive '" << name << "'";
  }

  if (strengthResults) {
    // An integer low bank releases with 1 (its one strength is highz).
    // An integer high bank releases with 0 (its zero strength is highz).
    bool integerBanks = isa<IntegerType>(scalarType);
    if (integerBanks) {
      Value zero = sim::SimLogicConstantOp::create(
          builder, location, logicType, builder.getIntegerAttr(scalarType, 0),
          builder.getIntegerAttr(scalarType, 0));
      (*strengthResults)[0] = sim::SimLogicCaseDifferenceMaskOp::create(
          builder, location, scalarType, (*strengthResults)[0], zero);
    }
    if (strengthDriverLvalues.empty())
      return emitError(location)
             << "conditional primitive has no polarity-specific drivers";
    if (schedulesDrives()) {
      std::optional<std::array<Value, 3>> driveDelays;
      if (!timingPathMaskedPlan && timingPathMaskedPlans.empty()) {
        FailureOr<std::array<Value, 3>> lowered = lowerDriveDelays(location);
        if (failed(lowered))
          return failure();
        driveDelays = *lowered;
      }
      for (Operation *output : outputs) {
        std::array<CapturedLValue, 2> targets;
        for (unsigned bank = 0; bank != 2; ++bank) {
          if (!selectStrengthBank(bank))
            return emitError(location)
                   << "conditional primitive has an incomplete driver bank";
          FailureOr<CapturedLValue> target = captureLValue(output, location);
          if (failed(target))
            return failure();
          targets[bank] = std::move(*target);
        }
        if (failed(driveStrengthPair(targets, *strengthResults, result,
                                     driveDelays, location)))
          return failure();
      }
      return success();
    }
    for (unsigned bank = 0; bank != 2; ++bank) {
      // Both polarity banks are one logical primitive driver. Store every low
      // bank first without publishing its transient result; the corresponding
      // high-bank stores then resolve each affected net from the completed
      // L/H representation.
      deferDriverResolution = bank == 0;
      if (!selectStrengthBank(bank))
        return emitError(location)
               << "conditional primitive has an incomplete driver bank";
      FailureOr<Value> converted =
          convert((*strengthResults)[bank], *outputType, false, location);
      if (failed(converted))
        return failure();
      for (Operation *output : outputs)
        if (failed(writeGateOutput(output, *converted, bank)))
          return failure();
    }
    deferDriverResolution = false;
    return success();
  }

  FailureOr<Value> converted = convert(result, *outputType, false, location);
  if (failed(converted))
    return failure();
  for (Operation *output : outputs)
    if (failed(writeGateOutput(output, *converted, std::nullopt)))
      return failure();
  return success();
}

bool UnitLowering::selectStrengthBank(unsigned bank) {
  for (auto &entry : strengthDriverLvalues) {
    if (!entry.second[bank])
      return false;
    lvalues[entry.first()] = entry.second[bank];
  }
  for (auto &entry : strengthNodeLvalues) {
    if (!entry.second[bank])
      return false;
    nodeLvalues[entry.first] = entry.second[bank];
  }
  return !strengthDriverLvalues.empty();
}

bool UnitLowering::schedulesDrives() {
  return timingPathMaskedPlan || !timingPathMaskedPlans.empty() ||
         timingPathDelays || runtimePropagationControl ||
         sim::has<sim::metadata::PropagationDelays>(function);
}

FailureOr<std::array<Value, 3>>
UnitLowering::lowerDriveDelays(Location location) {
  auto delays = sim::get<sim::metadata::PropagationDelays>(function);
  if (delays && (delays.empty() || delays.size() > 3))
    return function.emitError("invalid frozen propagation delays");
  auto timeConstant = [&](int64_t ticks) {
    return sim::SimTimeConstantOp::create(
        builder, location, sim::TimeType::get(function.getContext()),
        builder.getI64IntegerAttr(ticks));
  };
  auto codeUnitID = function->getAttrOfType<IntegerAttr>("code_unit_id");
  if (!codeUnitID)
    return function.emitError("delayed drive has no stable code unit identity");
  Value riseDelay;
  Value fallDelay;
  Value turnoffDelay;
  auto delayCells = sim::get<sim::metadata::VpiDelayCells>(function);
  if (!delayCells)
    delayCells = sim::get<sim::metadata::SdfDelayCells>(function);
  if (timingPathDelays) {
    riseDelay = (*timingPathDelays)[0];
    fallDelay = (*timingPathDelays)[1];
    turnoffDelay = (*timingPathDelays)[2];
  } else if (runtimePropagationControl) {
    auto dynamic = lowerRuntimePropagationDelays();
    if (failed(dynamic))
      return failure();
    std::tie(riseDelay, fallDelay, turnoffDelay) =
        std::tuple((*dynamic)[0], (*dynamic)[1], (*dynamic)[2]);
  } else if (delayCells) {
    // Load the delays that runtime SDF or VPI can replace.
    auto loaded = loadPropagationDelayCells(delayCells, location);
    if (failed(loaded))
      return failure();
    std::tie(riseDelay, fallDelay, turnoffDelay) =
        std::tuple((*loaded)[0], (*loaded)[1], (*loaded)[2]);
  } else {
    auto [rise, fall, turnoff] =
        timing::expandGateDelays(delays.asArrayRef().data(), delays.size());
    riseDelay = timeConstant(rise);
    fallDelay = timeConstant(fall);
    turnoffDelay = timeConstant(turnoff);
  }
  return std::array<Value, 3>{riseDelay, fallDelay, turnoffDelay};
}

LogicalResult UnitLowering::driveStrengthPair(
    std::array<CapturedLValue, 2> &targets, std::array<Value, 2> values,
    Value transition, const std::optional<std::array<Value, 3>> &delays,
    Location location) {
  CapturedLValue &low = targets[0], &high = targets[1];
  if (low.kind != CapturedLValue::Kind::Reference ||
      high.kind != CapturedLValue::Kind::Reference || !low.reference ||
      !high.reference || !isa<sim::DriverType>(low.reference.getType()) ||
      !isa<sim::DriverType>(high.reference.getType()))
    return emitError(location)
           << "delayed conditional primitive output is not a first-class net "
              "driver";
  // An integer low bank releases with 1 (its one strength is highz).
  // An integer high bank releases with 0 (its zero strength is highz).
  bool integerBanks = isa<IntegerType>(values[0].getType());
  FailureOr<Value> lowValue = convert(values[0], low.type, false, location,
                                      isSignedNode(low.semanticNode));
  FailureOr<Value> highValue = convert(values[1], high.type, false, location,
                                       isSignedNode(high.semanticNode));
  if (failed(lowValue) || failed(highValue))
    return failure();
  auto codeUnitID = function->getAttrOfType<IntegerAttr>("code_unit_id");
  if (!codeUnitID)
    return function.emitError("delayed drive has no stable code unit identity");
  if (nextInertialDriveComponent > UINT32_MAX)
    return function.emitError("too many delayed drive sites");
  if (delays) {
    recordImplicitWrite(low.reference);
    recordImplicitWrite(high.reference);
    sim::SimDriverDriveInertialStrengthPairOp::create(
        builder, location, low.reference, *lowValue, high.reference, *highValue,
        transition, (*delays)[0], (*delays)[1], (*delays)[2], codeUnitID,
        builder.getI32IntegerAttr(
            static_cast<uint32_t>(nextInertialDriveComponent++)));
    return success();
  }

  Operation *driverNode = low.semanticNode;
  while (isa_and_nonnull<semantic::SVElementSelectExpressionOp,
                         semantic::SVRangeSelectExpressionOp,
                         semantic::SVMemberAccessExpressionOp>(driverNode)) {
    SmallVector<Operation *> children = getChildren(driverNode);
    if (children.empty())
      break;
    driverNode = children.front();
  }
  TimingPathMaskedPlan *plan = nullptr;
  if (auto nodeID = driverNode
                        ? driverNode->getAttrOfType<IntegerAttr>("node_id")
                        : IntegerAttr{}) {
    uint64_t id = nodeID.getValue().getZExtValue();
    if (auto found = timingPathMaskedPlans.find(id);
        found != timingPathMaskedPlans.end()) {
      plan = &found->second;
      usedTimingPathMaskedPlans.insert(id);
    }
  }
  if (!plan && timingPathMaskedPlan)
    plan = &*timingPathMaskedPlan;
  if (!plan)
    return emitError(location)
           << "conditional primitive output has no masked path plan";
  if (plan->groups.empty() || plan->groups.size() > UINT32_MAX)
    return function.emitError("invalid strength-pair path group batch");
  std::optional<unsigned> width = sim::getPackedWidth(low.type);
  auto maskType = dyn_cast<IntegerType>(plan->coverageMask.getType());
  if (!width || !maskType || maskType.getWidth() != *width)
    return function.emitError("invalid strength-pair path mask width");
  auto logicType = sim::LogicType::get(function.getContext(), *width);
  auto toLogic = [&](Value value) -> FailureOr<Value> {
    if (!isa<IntegerType, sim::LogicType>(value.getType())) {
      FailureOr<Value> scalar = toPackedScalar(value, location);
      if (failed(scalar))
        return failure();
      value = *scalar;
    }
    if (isa<sim::LogicType>(value.getType()))
      return value;
    return Value(
        sim::SimLogicFromBitsOp::create(builder, location, logicType, value));
  };
  FailureOr<Value> previousLow = toLogic(
      sim::SimDriverReadOp::create(builder, location, low.type, low.reference));
  FailureOr<Value> previousHigh = toLogic(sim::SimDriverReadOp::create(
      builder, location, high.type, high.reference));
  Value nextLogic = transition;
  if (failed(previousLow) || failed(previousHigh))
    return function.emitError("strength-pair path values are not packed logic");
  APInt zeroBits = APInt::getZero(*width);
  APInt oneBits = APInt::getAllOnes(*width);
  auto logicConstant = [&](const APInt &value, const APInt &unknown) {
    return Value(sim::SimLogicConstantOp::create(
        builder, location, logicType, builder.getIntegerAttr(maskType, value),
        builder.getIntegerAttr(maskType, unknown)));
  };
  Value zeroLogic = logicConstant(zeroBits, zeroBits);
  Value oneLogic = logicConstant(oneBits, zeroBits);
  Value xLogic = logicConstant(zeroBits, oneBits);
  Value zLogic = logicConstant(oneBits, oneBits);
  Value onesMask = arith::ConstantOp::create(
      builder, location, maskType, builder.getIntegerAttr(maskType, oneBits));
  Value zeroMask = arith::ConstantOp::create(
      builder, location, maskType, builder.getIntegerAttr(maskType, zeroBits));
  auto packPulseTransitions = [&](const std::array<Value, 12> &masks) {
    IntegerType packedType = builder.getIntegerType(*width * 12);
    if (llvm::all_equal(masks)) {
      APInt replicate = APInt::getZero(packedType.getWidth());
      for (unsigned transition = 0; transition != 12; ++transition)
        replicate.setBit(transition * *width);
      Value extended =
          arith::ExtUIOp::create(builder, location, packedType, masks.front());
      Value factor = arith::ConstantOp::create(
          builder, location, packedType,
          builder.getIntegerAttr(packedType, replicate));
      return Value(arith::MulIOp::create(builder, location, extended, factor));
    }
    Value packed = arith::ConstantOp::create(
        builder, location, packedType, builder.getIntegerAttr(packedType, 0));
    for (auto [transition, mask] : llvm::enumerate(masks)) {
      Value extended =
          arith::ExtUIOp::create(builder, location, packedType, mask);
      if (transition != 0) {
        Value shift = arith::ConstantOp::create(
            builder, location, packedType,
            builder.getIntegerAttr(packedType, transition * *width));
        extended = arith::ShLIOp::create(builder, location, extended, shift);
      }
      packed = arith::OrIOp::create(builder, location, packed, extended);
    }
    return packed;
  };
  auto equalMask = [&](Value value, Value constant) {
    Value difference = sim::SimLogicCaseDifferenceMaskOp::create(
        builder, location, maskType, value, constant);
    return Value(
        arith::XOrIOp::create(builder, location, difference, onesMask));
  };
  Value lowOff = integerBanks ? oneLogic : zLogic;
  Value highOff = integerBanks ? zeroLogic : zLogic;
  Value previousZero = arith::AndIOp::create(builder, location,
                                             equalMask(*previousLow, zeroLogic),
                                             equalMask(*previousHigh, highOff));
  Value previousOne =
      arith::AndIOp::create(builder, location, equalMask(*previousLow, lowOff),
                            equalMask(*previousHigh, oneLogic));
  Value previousZ =
      arith::AndIOp::create(builder, location, equalMask(*previousLow, lowOff),
                            equalMask(*previousHigh, highOff));
  // IEEE 1800-2017 28.12.2 defines the L/H strength-pair encoding, and
  // 30.5.1/30.5.2 select module-path delays from the complete 0/1/X/Z
  // transition. Reconstruct Z explicitly; treating a released driver as
  // X would select the wrong member of a 6- or 12-delay declaration.
  Value previousLogical =
      sim::SimLogicMuxOp::create(builder, location, logicType,
                                 sim::SimLogicFromBitsOp::create(
                                     builder, location, logicType, previousOne),
                                 oneLogic, xLogic);
  previousLogical = sim::SimLogicMuxOp::create(
      builder, location, logicType,
      sim::SimLogicFromBitsOp::create(builder, location, logicType, previousZ),
      zLogic, previousLogical);
  previousLogical = sim::SimLogicMuxOp::create(
      builder, location, logicType,
      sim::SimLogicFromBitsOp::create(builder, location, logicType,
                                      previousZero),
      zeroLogic, previousLogical);

  std::array<Value, 12> transitions;
  Value consumed = zeroMask;
  if (plan->transitionIndependent) {
    Value difference = sim::SimLogicCaseDifferenceMaskOp::create(
        builder, location, maskType, previousLogical, nextLogic);
    consumed = difference;
    transitions.fill(difference);
  } else {
    std::array<Value, 4> oldSymbols;
    std::array<Value, 4> newSymbols;
    for (unsigned symbol = 0; symbol != 4; ++symbol) {
      Value constant = symbol == 0   ? zeroLogic
                       : symbol == 1 ? oneLogic
                       : symbol == 2 ? xLogic
                                     : zLogic;
      oldSymbols[symbol] = equalMask(previousLogical, constant);
      newSymbols[symbol] = equalMask(nextLogic, constant);
    }
    constexpr std::array<unsigned, 12> from = {0, 1, 0, 3, 1, 3,
                                               0, 2, 1, 2, 2, 3};
    constexpr std::array<unsigned, 12> to = {1, 0, 3, 1, 3, 0,
                                             2, 1, 2, 0, 3, 2};
    for (unsigned index = 0; index != transitions.size(); ++index) {
      transitions[index] = arith::AndIOp::create(
          builder, location, oldSymbols[from[index]], newSymbols[to[index]]);
      consumed =
          arith::OrIOp::create(builder, location, consumed, transitions[index]);
    }
  }
  if (!plan->edgePending.empty()) {
    // IEEE 1800-2017 28.12.2 permits the L/H range to change while the
    // resolved primitive value remains X. Under 30.4.3 that destination
    // evaluation still consumes its sampled source-edge qualification;
    // retain it only where the two-bank contribution did not change.
    auto lowBits = toLogic(*lowValue);
    auto highBits = toLogic(*highValue);
    if (failed(lowBits) || failed(highBits))
      return failure();
    Value bankDifference = arith::OrIOp::create(
        builder, location,
        sim::SimLogicCaseDifferenceMaskOp::create(builder, location, maskType,
                                                  *previousLow, *lowBits),
        sim::SimLogicCaseDifferenceMaskOp::create(builder, location, maskType,
                                                  *previousHigh, *highBits));
    bankDifference = arith::AndIOp::create(builder, location, bankDifference,
                                           plan->coverageMask);
    consumed =
        arith::OrIOp::create(builder, location, consumed, bankDifference);
    Value retained =
        arith::XOrIOp::create(builder, location, consumed, onesMask);
    for (Value pendingRef : plan->edgePending) {
      Value pending =
          sim::SimRefLoadOp::create(builder, location, maskType, pendingRef);
      pending = arith::AndIOp::create(builder, location, pending, retained);
      sim::SimRefStoreOp::create(builder, location, pending, pendingRef);
    }
  }
  uint32_t component = static_cast<uint32_t>(nextInertialDriveComponent++);
  uint32_t groupCount = static_cast<uint32_t>(plan->groups.size());
  recordImplicitWrite(low.reference);
  recordImplicitWrite(high.reference);
  for (auto [groupIndex, group] : llvm::enumerate(plan->groups)) {
    std::array<Value, 3> runtimeMasks{zeroMask, zeroMask, zeroMask};
    auto add = [&, &group = group](unsigned bank, unsigned transition) {
      Value selected = arith::AndIOp::create(
          builder, location, group.masks[transition], transitions[transition]);
      runtimeMasks[bank] =
          arith::OrIOp::create(builder, location, runtimeMasks[bank], selected);
    };
    for (unsigned transition : {0u, 3u, 7u})
      add(0, transition);
    for (unsigned transition : {1u, 5u, 9u})
      add(1, transition);
    for (unsigned transition : {2u, 4u, 10u})
      add(2, transition);
    for (unsigned transition : {6u, 8u, 11u})
      add(0, transition);
    Value pulseTransitions =
        group.pulseControlled ? packPulseTransitions(group.masks) : Value{};
    sim::SimDriverDriveInertialPathStrengthPairOp::create(
        builder, location, low.reference, *lowValue, high.reference, *highValue,
        nextLogic, plan->coverageMask, runtimeMasks[0], runtimeMasks[1],
        runtimeMasks[2], pulseTransitions, group.delay, group.delay,
        group.delay, codeUnitID, builder.getI32IntegerAttr(component),
        builder.getI32IntegerAttr(static_cast<uint32_t>(groupIndex)),
        builder.getI32IntegerAttr(groupCount),
        builder.getI64IntegerAttr(group.pulseControlled ? group.pulseReject
                                                        : -1),
        builder.getI64IntegerAttr(group.pulseControlled ? group.pulseError
                                                        : -1),
        builder.getBoolAttr(group.pulseControlled && group.pulseOnDetect),
        builder.getBoolAttr(group.pulseControlled && group.pulseShowCancelled));
  }
  return success();
}

FailureOr<Value>
UnitLowering::lowerHighZValue(semantic::SVHighZValueExpressionOp op) {
  SmallVector<Operation *> children = getChildren(op);
  Location location = getSemanticLocation(op);
  FailureOr<Value> value = lowerExpression(children[0]);
  if (failed(value))
    return failure();
  bool shared = !strengthDriverLvalues.empty();
  std::optional<uint64_t> storage = op.getMaskStorage();
  if (!shared && !storage)
    return value;
  // The value has the operands of the mask, so the unit waits for them already.
  llvm::SaveAndRestore excluded(sensitivityExcluded, true);
  FailureOr<Value> mask = lowerExpression(children[1]);
  if (succeeded(mask))
    mask = toPackedScalar(*mask, location);
  if (failed(mask))
    return failure();
  if (storage)
    sim::SimRefStoreOp::create(builder, location, *mask,
                               getContextStorage(*storage, mask->getType()));
  if (shared)
    highZMask = *mask;
  return value;
}

FailureOr<Value>
UnitLowering::lowerHighZReference(semantic::SVHighZReferenceExpressionOp op) {
  Location location = getSemanticLocation(op);
  FailureOr<Type> type = getNormalizedSemanticType(op);
  if (failed(type))
    return failure();
  Type bits = builder.getIntegerType(*sim::getPackedWidth(*type));
  Value result;
  for (int64_t storage : op.getMasks()) {
    highZReads.insert({static_cast<uint64_t>(storage), bits});
    Value mask = sim::SimRefLoadOp::create(builder, location, bits,
                                           getContextStorage(storage, bits));
    result = result
                 ? Value(arith::AndIOp::create(builder, location, result, mask))
                 : mask;
  }
  return convert(result, *type, false, location);
}

bool UnitLowering::namesDriver(const CapturedLValue &target) {
  return (target.reference &&
          isa<sim::DriverType>(target.reference.getType())) ||
         llvm::any_of(target.children, namesDriver);
}

LogicalResult UnitLowering::scheduleHighZDriver(
    std::array<CapturedLValue, 2> &targets, std::array<Value, 2> values,
    Value transition, const std::optional<std::array<Value, 3>> &delays,
    Location location) {
  auto extract = [&](uint64_t low, unsigned width) {
    return std::pair(
        std::array<Value, 2>{
            extractScalarBits(values[0], low, width, location),
            extractScalarBits(values[1], low, width, location)},
        extractScalarBits(transition, low, width, location));
  };
  if (targets[1].kind == CapturedLValue::Kind::Concatenation) {
    uint64_t low = *sim::getPackedWidth(transition.getType());
    for (size_t index = 0; index != targets[1].children.size(); ++index) {
      std::array<CapturedLValue, 2> parts{targets[0].children[index],
                                          targets[1].children[index]};
      unsigned width = *sim::getPackedWidth(parts[1].type);
      low -= width;
      auto [partValues, partTransition] = extract(low, width);
      if (failed(scheduleHighZDriver(parts, partValues, partTransition, delays,
                                     location)))
        return failure();
    }
    return success();
  }
  if (isClippedDriver(targets[1])) {
    // Only the bits that the net has are driven (11.5.1).
    if (!targets[1].reference)
      return success();
    uint64_t low = targets[1].sourceLow;
    for (CapturedLValue &target : targets) {
      target.type =
          cast<sim::DriverType>(target.reference.getType()).getElementType();
      target.sourceLow = 0;
    }
    std::tie(values, transition) =
        extract(low, *sim::getPackedWidth(targets[1].type));
  }
  for (CapturedLValue &target : targets) {
    Type scalar = values[0].getType();
    if (target.type == scalar || !target.reference ||
        !isa<sim::DriverType>(target.reference.getType()))
      continue;
    target.reference = sim::SimDriverExtractOp::create(
        builder, location, sim::DriverType::get(function.getContext(), scalar),
        target.reference, 0);
    target.type = scalar;
  }
  if (!delays)
    return driveStrengthPair(targets, values, transition, delays, location);
  // One delay for the whole vector: the turn-off delay if all bits become z,
  // the fall delay if all become 0, else the rise delay (10.3.3).
  auto [rise, fall, turnoff] = *delays;
  auto type = cast<IntegerType>(values[0].getType());
  Value ones = arith::ConstantOp::create(
      builder, location,
      builder.getIntegerAttr(type, APInt::getAllOnes(type.getWidth())));
  Value zero = arith::ConstantOp::create(builder, location,
                                         builder.getIntegerAttr(type, 0));
  auto equal = [&](Value left, Value right) -> Value {
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                 left, right);
  };
  Value noHigh = equal(values[1], zero);
  Value isHighZ =
      arith::AndIOp::create(builder, location, noHigh, equal(values[0], ones));
  // A low bank of 0 drives every bit to 0.
  Value isZero = equal(values[0], zero);
  Value delay = arith::SelectOp::create(builder, location, isZero, fall, rise);
  delay = arith::SelectOp::create(builder, location, isHighZ, turnoff, delay);
  return driveStrengthPair(targets, values, transition,
                           std::array<Value, 3>{delay, delay, delay}, location);
}

LogicalResult UnitLowering::writeHighZDriver(
    function_ref<FailureOr<CapturedLValue>()> capture, Value value,
    Location location) {
  Value mask = std::exchange(highZMask, {});
  std::array<CapturedLValue, 2> targets;
  for (unsigned bank = 0; bank != 2; ++bank) {
    if (!selectStrengthBank(bank))
      return function.emitError("shared net driver has no strength banks");
    FailureOr<CapturedLValue> target = capture();
    if (failed(target))
      return failure();
    targets[bank] = std::move(*target);
  }
  FailureOr<Value> converted = convert(value, targets[1].type, false, location);
  FailureOr<Value> scalar = succeeded(converted)
                                ? toPackedScalar(*converted, location)
                                : FailureOr<Value>(failure());
  if (failed(scalar))
    return failure();
  auto type = dyn_cast<IntegerType>(scalar->getType());
  if (!type || type != mask.getType())
    return function.emitError("z mask does not match the driven value");
  // The low bank can only drive 0 and the high bank only 1, so 1 releases a bit
  // of the low bank and 0 one of the high bank.
  Value ones = arith::ConstantOp::create(
      builder, location,
      builder.getIntegerAttr(type, APInt::getAllOnes(type.getWidth())));
  Value driven = arith::XOrIOp::create(builder, location, mask, ones);
  std::array<Value, 2> values{
      arith::OrIOp::create(builder, location, *scalar, mask),
      arith::AndIOp::create(builder, location, *scalar, driven)};
  if (continuousProjection || !schedulesDrives()) {
    // The net is resolved once, after both banks are written.
    for (unsigned bank = 0; bank != 2; ++bank) {
      llvm::SaveAndRestore defer(deferDriverResolution, bank == 0);
      llvm::SaveAndRestore low(writesLowBank, bank == 0);
      if (failed(writeCapturedLValue(targets[bank], values[bank], false, false,
                                     location)))
        return failure();
    }
    return success();
  }
  std::optional<std::array<Value, 3>> delays;
  if (!timingPathMaskedPlan && timingPathMaskedPlans.empty()) {
    FailureOr<std::array<Value, 3>> lowered = lowerDriveDelays(location);
    if (failed(lowered))
      return failure();
    delays = *lowered;
  }
  auto logicType = sim::LogicType::get(function.getContext(), type.getWidth());
  auto toLogic = [&](Value bits) {
    return sim::SimLogicFromBitsOp::create(builder, location, logicType, bits);
  };
  auto planes =
      builder.getIntegerAttr(type, APInt::getAllOnes(type.getWidth()));
  Value highZ = sim::SimLogicConstantOp::create(builder, location, logicType,
                                                planes, planes);
  Value transition = sim::SimLogicBitwiseMuxOp::create(
      builder, location, logicType, toLogic(mask), highZ, toLogic(*scalar));
  return scheduleHighZDriver(targets, values, transition, delays, location);
}

LogicalResult UnitLowering::writeGateOutput(Operation *output, Value value,
                                            std::optional<uint32_t> bank) {
  Location location = getSemanticLocation(output);
  // IEEE 1800-2023 38.32: VPI may give a gate without a delay specification
  // delays. Its drive stays plain; mark it so its bytecode drives through
  // the gate's inertial site once VPI does.
  bool writable = sim::has<sim::metadata::VpiPrimitiveDelaySource>(function);
  if (writable)
    gateOutputSite = sim::VPIDelaySiteAttr::get(function.getContext(), bank);
  gateOutputDrives = 0;
  LogicalResult written = writeLValue(output, value, false, false, location);
  gateOutputSite = {};
  if (failed(written))
    return failure();
  if (writable && !gateOutputDrives)
    return emitError(location) << "VPI-writable gate output has no plain "
                                  "net driver";
  return success();
}
LogicalResult UnitLowering::lowerStatement(Operation *op) {
  LogicalResult result = lowerStatementBody(op);
  if (succeeded(result))
    failedStatement.reset();
  else if (!failedStatement)
    failedStatement = getSemanticLocation(op);
  return result;
}

LogicalResult UnitLowering::lowerStatementBody(Operation *op) {
  if (op == checkerSampledStatement) {
    checkerSampledStatement = nullptr;
    checkerSampledControl->walk([&](Operation *nested) {
      if (!isa<semantic::SVNamedValueExpressionOp,
               semantic::SVHierarchicalValueExpressionOp>(nested))
        return;
      if (auto path = nested->getAttrOfType<StringAttr>("referenced_path"))
        if (Value reference = values.lookup(path.getValue()))
          currentValueReferences.insert(reference);
    });
    bool savedSampleValues = sampleAssertionValues;
    sampleAssertionValues = true;
    LogicalResult result = lowerStatement(op);
    sampleAssertionValues = savedSampleValues;
    currentValueReferences.clear();
    return result;
  }
  SmallVector<Operation *> children = getChildren(op);
  Location location = getSemanticLocation(op);
  builder.setInsertionPointToEnd(current);
  emitVPICheckpoint(op);
  bool enteredStatementScope =
      !isa<semantic::SVBlockStatementOp>(op) && enterVPIStatementFrame(op);
  llvm::scope_exit leaveStatementScope([&] {
    if (!enteredStatementScope)
      return;
    if (current->empty() || !current->back().hasTrait<OpTrait::IsTerminator>())
      emitVPIFrameLeaves(vpiFrameScopes.size() - 1, getSemanticLocation(op));
    vpiFrameScopes.pop_back();
  });

  if (auto point = cov::get<cov::LinePointIndex>(op);
      point && !isa<semantic::SVConcurrentAssertionStatementOp>(op)) {
    Value context = function.getBody().front().getArgument(0);
    Value enabled = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    sim::SimCoveragePointHitOp::create(builder, location, context, enabled,
                                       point);
  }

  // IEEE 1800-2017 8.7 places derived property initialization after an
  // explicit super.new and before the remaining constructor statements.
  // Prepare therefore leaves default property initialization at that exact
  // point in the semantic statement sequence. Clone this deliberately mixed
  // Simulation fragment into the CFG while remapping its value and field-ref
  // SSA values, then let erasure of the semantic root discard the originals.
  if (sim::has<sim::metadata::PreparedInitializer>(op)) {
    if (!isa<arith::ConstantOp, sim::SimLogicConstantOp,
             sim::SimAggregateDefaultOp, sim::SimClassNullOp,
             sim::SimCovergroupNullOp, sim::SimVirtualInterfaceNullOp,
             sim::SimChandleNullOp, sim::SimManagedNullOp,
             sim::SimProcessNullOp, sim::SimEventCreateOp,
             sim::SimAggregateCreateEventsOp, sim::SimAggregateCreateStringsOp,
             sim::SimAggregateInsertOp, sim::SimAggregateConstructOp,
             sim::SimContainerCreateOp, sim::SimContainerWriteOp,
             sim::SimAssocCreateOp, sim::SimAssocWriteOp,
             sim::SimAssocSetDefaultOp, sim::SimStringLiteralOp,
             sim::SimPackedUnflattenOp, sim::SimEventNullOp,
             sim::SimClassFieldRefOp, sim::SimManagedStoreOp>(op)) {
      emitError(location) << "unsupported prepared property initializer op: "
                          << op->getName();
      return failure();
    }
    // Prepared operands live in the entry block, which dominates the
    // fragment even after a termination poll split it from `current`.
    for (Value operand : op->getOperands()) {
      if (operand.getParentBlock() == current ||
          operand.getParentBlock() == &function.getBody().front() ||
          preparedInitializerMapping.contains(operand))
        continue;
      emitError(location)
          << "prepared property initializer has an unmapped nested operand";
      return failure();
    }
    Operation *cloned = builder.clone(*op, preparedInitializerMapping);
    // No operation in this straight-line fragment refers to another operation
    // symbolically; only SSA result mappings must survive to the next item.
    preparedInitializerMapping.erase(op);
    sim::remove<sim::metadata::PreparedInitializer>(cloned);
    if (isa<sim::SimManagedStoreOp>(op))
      preparedInitializerMapping.clear();
    return success();
  }

  if (auto path = sim::get<sim::metadata::InitializeStatic>(op)) {
    Value destination = lvalues.lookup(path.getValue());
    auto referenceType = destination
                             ? dyn_cast<sim::RefType>(destination.getType())
                             : sim::RefType{};
    if (!referenceType) {
      emitError(location)
          << "static class property initializer has no reference binding: "
          << path.getValue();
      return failure();
    }
    if (auto ordinalAttr = sim::get<sim::metadata::InitializeSubelement>(op)) {
      int64_t ordinal = ordinalAttr.getInt();
      Type aggregateType = referenceType.getElementType();
      if (ordinal < 0 || static_cast<uint64_t>(ordinal) >=
                             sim::getAggregateNumElements(aggregateType)) {
        emitError(location)
            << "aggregate member initializer ordinal " << ordinal
            << " is out of range for " << aggregateType;
        return failure();
      }
      Type fieldType =
          sim::getAggregateElementType(aggregateType, unsigned(ordinal));
      destination = sim::SimRefSubelementOp::create(
                        builder, location,
                        sim::RefType::get(function.getContext(), fieldType),
                        destination, builder.getDenseI64ArrayAttr({ordinal}))
                        .getResult();
      referenceType = cast<sim::RefType>(destination.getType());
    }
    FailureOr<Value> value = lowerExpression(op);
    if (failed(value))
      return failure();
    FailureOr<Value> converted = convert(*value, referenceType.getElementType(),
                                         isSignedNode(op), location);
    if (failed(converted))
      return failure();
    sim::SimRefStoreOp::create(builder, location,
                               copyInitialValue(*converted, location),
                               destination);
    if (auto owner = sim::get<sim::metadata::InitializeTypeOptionOwner>(op)) {
      auto kind = sim::get<sim::metadata::InitializeTypeOptionKind>(op);
      auto module = designOp->getParentOfType<ModuleOp>();
      // Semantic declarations are siblings of the isolated simulation design.
      // Resolve its qualified reference through the shared module tables.
      auto group =
          lookupNearestSymbolFrom<semantic::SVCovergroupTypeOp>(module, owner);
      Operation *item = nullptr;
      if (!group) {
        item = lookupNearestSymbolFrom<semantic::SVCoverpointSymbolOp>(module,
                                                                       owner);
        if (!item)
          item = lookupNearestSymbolFrom<semantic::SVCoverCrossSymbolOp>(module,
                                                                         owner);
        if (item)
          group = item->getParentOfType<semantic::SVCovergroupTypeOp>();
      }
      if (!group || !kind)
        return emitError(location)
               << "static type option initializer has no typed owner or kind";
      if (failed(publishCovergroupTypeOption(group, item, kind.getValue(),
                                             *converted, isSignedNode(op),
                                             location)))
        return failure();
    }
    if (auto snapshotID =
            sim::get<sim::metadata::InitializeSampleDefault>(op)) {
      Value original = lvalues.lookup(path.getValue());
      Value snapshot = sim::SimContextStorageOp::create(
          builder, location, original.getType(),
          function.getBody().front().getArgument(0), snapshotID);
      if (auto ordinal = sim::get<sim::metadata::InitializeSubelement>(op))
        snapshot = sim::SimRefSubelementOp::create(
            builder, location, destination.getType(), snapshot,
            builder.getDenseI64ArrayAttr({ordinal.getInt()}));
      // The variable holds the containers it was initialized with, and its
      // later element writes change them in place; the default sampled value
      // keeps the declaration's value (IEEE 1800-2023 16.5.1).
      sim::SimRefStoreOp::create(builder, location,
                                 cloneSequentialValue(*converted, location),
                                 snapshot);
    }
    return success();
  }
  if (auto path = sim::get<sim::metadata::InitializeNet>(op)) {
    Value destination = lvalues.lookup(path.getValue());
    auto driverType = destination
                          ? dyn_cast<sim::DriverType>(destination.getType())
                          : sim::DriverType{};
    if (!driverType) {
      emitError(location) << "net initializer has no driver binding: "
                          << path.getValue();
      return failure();
    }
    FailureOr<Value> value = lowerExpression(op);
    if (failed(value))
      return failure();
    auto capture = [&]() -> FailureOr<CapturedLValue> {
      CapturedLValue captured;
      captured.semanticNode = op;
      captured.type = driverType.getElementType();
      captured.reference = lvalues.lookup(path.getValue());
      return captured;
    };
    if (highZMask)
      return writeHighZDriver(capture, *value, location);
    FailureOr<CapturedLValue> captured = capture();
    return writeCapturedLValue(*captured, *value, isSignedNode(op), false,
                               location);
  }
  if (auto field = sim::get<sim::metadata::InitializeField>(op)) {
    if (!thisObject) {
      emitError(location) << "class property initializer has no this object";
      return failure();
    }
    FailureOr<Value> value = lowerExpression(op);
    if (failed(value))
      return failure();
    // IEEE 1800-2017 8.8: the declaration initializer is assigned to the
    // property on construction, so the property's own type governs. The
    // initializer's type need not already be it -- `bit x = 1'b0` initializes
    // a scalar property from a self-determined `bit [0:0]` literal.
    auto property =
        lookupNearestSymbolFrom<sim::SimClassFieldDeclOp>(function, field);
    if (!property) {
      emitError(location) << "class property initializer has no declared "
                             "property: "
                          << field.getValue();
      return failure();
    }
    FailureOr<Value> converted =
        convert(*value, property.getType(), isSignedNode(op), location);
    if (failed(converted))
      return failure();
    auto objectType = cast<sim::ClassHandleType>(thisObject.getType());
    Type referenceType = sim::ManagedRefType::get(
        function.getContext(), property.getType(), objectType.getClassName());
    Value reference = sim::SimClassFieldRefOp::create(
        builder, location, referenceType, thisObject, field);
    sim::SimManagedStoreOp::create(builder, location,
                                   copyInitialValue(*converted, location),
                                   reference);
    return success();
  }
  if (isa<semantic::SVEmptyStatementOp>(op))
    return success();
  if (auto assertion = dyn_cast<semantic::SVImmediateAssertionStatementOp>(op))
    return lowerImmediateAssertion(assertion);
  if (auto assertion = dyn_cast<semantic::SVConcurrentAssertionStatementOp>(op))
    return lowerConcurrentAssertion(assertion);
  if (isa<semantic::SVExpressionStatementOp>(op)) {
    if (children.size() != 1) {
      unsupported(op) << " (expression statement arity)";
      return failure();
    }
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(children.front())) {
      auto resultType = call->getAttrOfType<TypeAttr>("semantic_type");
      // IEEE 1800-2017 13.4.1 makes this legal but requires a warning. An
      // explicit void cast is the standard spelling that deliberately
      // discards the result without one.
      if (resultType && !isa<semantic::VoidType>(resultType.getValue()) &&
          !call.getIsVoidCasted())
        emitWarning(getSemanticLocation(call))
            << "calling nonvoid function '" << call.getCalleeName()
            << "' as a statement discards its return value";
    }
    return success(succeeded(lowerExpression(children.front())));
  }
  // A force of a net overrides all its drivers (IEEE 1800-2023 10.6.2), so
  // its target is the net also where the process drives the net through a
  // clocking output and an assignment names that driver.
  auto lowerOverrideTarget = [&](Operation *node) -> FailureOr<Value> {
    SmallVector<std::pair<StringRef, Value>> drivers;
    node->walk([&](Operation *nested) {
      auto path = nested->getAttrOfType<StringAttr>("referenced_path");
      Value driver = path ? lvalues.lookup(path.getValue()) : Value{};
      Value net = path ? values.lookup(path.getValue()) : Value{};
      if (driver && net && isa<sim::DriverType>(driver.getType()) &&
          isa<sim::NetType>(net.getType())) {
        drivers.emplace_back(path.getValue(), driver);
        lvalues[path.getValue()] = net;
      }
    });
    FailureOr<Value> target = lowerExpression(node, true);
    for (auto [path, driver] : drivers)
      lvalues[path] = driver;
    return target;
  };
  if (auto override = dyn_cast<semantic::SVProceduralAssignStatementOp>(op)) {
    if (children.size() != 1) {
      unsupported(op) << " (procedural force/assign arity)";
      return failure();
    }
    auto assignment =
        dyn_cast<semantic::SVAssignmentExpressionOp>(children.front());
    SmallVector<Operation *> assignmentChildren =
        assignment ? getChildren(assignment) : SmallVector<Operation *>{};
    if (!assignment || assignmentChildren.size() != 2) {
      unsupported(op) << " (procedural force/assign expression)";
      return failure();
    }

    Operation *lhs = assignmentChildren[0];
    bool isAssign = !override.getIsForce();
    struct OverrideTarget {
      Value handle;
      Type elementType;
      unsigned width;
    };
    SmallVector<OverrideTarget> targets;
    SmallVector<Operation *> targetNodes;
    bool concatenated = isa<semantic::SVConcatenationExpressionOp>(lhs);
    std::function<LogicalResult(Operation *)> collectTarget =
        [&](Operation *node) -> LogicalResult {
      if (isa<semantic::SVConcatenationExpressionOp>(node)) {
        for (Operation *child : getChildren(node))
          if (failed(collectTarget(child)))
            return failure();
        return success();
      }
      bool selected = isa<semantic::SVElementSelectExpressionOp,
                          semantic::SVRangeSelectExpressionOp>(node);
      if (!isa<semantic::SVNamedValueExpressionOp,
               semantic::SVHierarchicalValueExpressionOp>(node) &&
          !selected) {
        emitError(getSemanticLocation(node))
            << "force and procedural assign require whole variables, whole "
               "built-in nets, constant built-in net selects, or a "
               "concatenation of those targets";
        return failure();
      }
      auto rejectPart = [&] {
        return emitError(getSemanticLocation(node))
               << "force cannot name a part of a variable or of a modport "
                  "expression";
      };
      // The operands of a modport expression can be variables and nets.
      if (selected && getSelectedAggregate(node))
        return rejectPart();
      FailureOr<Value> lowered = lowerOverrideTarget(node);
      if (failed(lowered))
        return failure();
      if (selected && !isa<sim::NetType>((*lowered).getType()))
        return rejectPart();
      auto referenceType = dyn_cast<sim::RefType>((*lowered).getType());
      auto managedType = dyn_cast<sim::ManagedRefType>((*lowered).getType());
      auto netType = dyn_cast<sim::NetType>((*lowered).getType());
      if ((!referenceType && !managedType && !netType) ||
          ((referenceType || netType) &&
           !isStaticallyAllocatedOverrideTarget(*lowered))) {
        emitError(getSemanticLocation(node))
            << "force and procedural assign require statically allocated "
               "storage; object properties use managed storage";
        return failure();
      }
      if (isAssign && netType) {
        emitError(getSemanticLocation(node))
            << "procedural assign requires variable targets";
        return failure();
      }
      Type elementType = referenceType ? referenceType.getElementType()
                         : managedType ? managedType.getElementType()
                                       : netType.getElementType();
      std::optional<unsigned> width = getOverrideBitWidth(elementType);
      if (!width) {
        emitError(getSemanticLocation(node))
            << "force and procedural assign require fixed executable storage";
        return failure();
      }
      targets.push_back({*lowered, elementType, *width});
      targetNodes.push_back(node);
      return success();
    };
    if (failed(collectTarget(lhs)) || targets.empty())
      return failure();
    FailureOr<Type> overrideValueType = getNormalizedSemanticType(lhs);
    if (failed(overrideValueType))
      return failure();
    if (!concatenated)
      overrideValueType = targets.front().elementType;

    Operation *rhs = assignmentChildren[1];
    llvm::SetVector<Value> evaluatedDependencies;
    llvm::SetVector<Value> *savedDependencies = observedDependencies;
    observedDependencies = &evaluatedDependencies;
    const bool reportsManagedReads =
        sim::has<sim::metadata::ReportsManagedReads>(rhs);
    Value processContext = function.getBody().front().getArgument(0);
    if (reportsManagedReads)
      sim::SimObserverReadsBeginOp::create(builder, location, processContext);
    FailureOr<Value> value = lowerExpression(rhs);
    observedDependencies = savedDependencies;
    if (failed(value))
      return failure();
    FailureOr<Value> converted =
        convert(*value, *overrideValueType, isSignedNode(rhs), location);
    if (failed(converted))
      return failure();
    // The release of the variable evaluates the expression again (10.6.2).
    SmallVector<int64_t> releaseEpochs;
    if (auto epochs = sim::get<sim::metadata::ReleaseEpochStorage>(override))
      llvm::append_range(releaseEpochs, epochs.asArrayRef());
    if (isAssign)
      for (Operation *node : targetNodes)
        setReleaseOwner(node, releaseEpochs.empty() ? 0 : releaseEpochs[0]);
    // A whole array on the right can change in place. Watch the source
    // before the assignment makes a copy (10.6).
    auto reportResult = [&](OpBuilder &b, Value context, Value result) {
      if (!reportsManagedReads ||
          !isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
              result.getType()))
        return;
      Value watch = sim::SimManagedWatchOp::create(
          b, location, sim::ManagedWatchType::get(b.getContext()), result,
          sim::ManagedWatchKind::ContainerSize);
      sim::SimObserverManagedReadOp::create(b, location, context, watch);
    };
    auto splitOverrideValue =
        [&](OpBuilder &splitBuilder,
            Value composite) -> FailureOr<SmallVector<Value>> {
      if (!concatenated)
        return SmallVector<Value>{composite};
      Type compositeScalarType = sim::getPackedScalarType(composite.getType());
      if (!compositeScalarType)
        return emitError(location)
                   << "procedural override concatenation is not packed",
               failure();
      Value scalar = composite;
      if (scalar.getType() != compositeScalarType)
        scalar = sim::SimPackedFlattenOp::create(splitBuilder, location,
                                                 compositeScalarType, scalar);
      std::optional<unsigned> totalWidth =
          sim::getPackedWidth(scalar.getType());
      if (!totalWidth)
        return emitError(location)
                   << "procedural override concatenation is not packed",
               failure();
      uint64_t trailing = *totalWidth;
      SmallVector<Value> parts;
      parts.reserve(targets.size());
      for (const OverrideTarget &target : targets) {
        if (target.width > trailing)
          return emitError(location)
                     << "procedural override concatenation width is "
                        "inconsistent",
                 failure();
        trailing -= target.width;
        Type scalarType = sim::getPackedScalarType(target.elementType);
        if (!scalarType)
          return emitError(location)
                     << "procedural override concatenation target is not "
                        "packed",
                 failure();
        Value part;
        if (isa<sim::LogicType>(scalar.getType())) {
          part = sim::SimLogicExtractOp::create(
              splitBuilder, location,
              sim::LogicType::get(function.getContext(), target.width), scalar,
              splitBuilder.getI64IntegerAttr(trailing));
          // One four-state target makes the whole value four-state.
          if (part.getType() != scalarType)
            part = sim::SimLogicToBitsOp::create(splitBuilder, location,
                                                 scalarType, part);
        } else {
          auto integer = dyn_cast<IntegerType>(scalar.getType());
          auto selected = dyn_cast<IntegerType>(scalarType);
          if (!integer || !selected)
            return failure();
          Value shifted = scalar;
          if (trailing != 0) {
            Value amount = arith::ConstantOp::create(
                splitBuilder, location, integer,
                splitBuilder.getIntegerAttr(integer, trailing));
            shifted =
                arith::ShRUIOp::create(splitBuilder, location, scalar, amount);
          }
          part = selected == integer
                     ? shifted
                     : Value(arith::TruncIOp::create(splitBuilder, location,
                                                     selected, shifted));
        }
        if (part.getType() != target.elementType)
          part = sim::SimPackedUnflattenOp::create(splitBuilder, location,
                                                   target.elementType, part);
        parts.push_back(part);
      }
      if (trailing != 0)
        return emitError(location)
                   << "procedural override concatenation does not consume its "
                      "value",
               failure();
      return parts;
    };

    // IEEE 1800-2017 10.6 requires a nonconstant RHS to remain continuously
    // active until release/deassign. Reuse the computed-event observer plan so
    // reevaluation is driven by its exact static dependencies rather than by
    // scheduler polling. A dependency-free expression needs only the immediate
    // publication below.
    if (!sim::has<sim::metadata::Observer>(rhs)) {
      FailureOr<SmallVector<Value>> parts =
          splitOverrideValue(builder, *converted);
      if (failed(parts))
        return failure();
      for (auto [target, part] : llvm::zip_equal(targets, *parts))
        sim::SimOverrideOp::create(builder, location, target.handle, part,
                                   builder.getBoolAttr(isAssign));
      return success();
    }
    // Report each read where it occurs. A read in one arm of a conditional
    // need not be available at the end of the expression.
    SmallVector<Value> dynamicDependencies;
    for (Value dependency : evaluatedDependencies) {
      if (!isa<sim::ManagedWatchType>(dependency.getType()))
        continue;
      if (!reportsManagedReads) {
        dynamicDependencies.push_back(dependency);
        continue;
      }
      OpBuilder::InsertionGuard guard(builder);
      builder.setInsertionPointAfterValue(dependency);
      sim::SimObserverManagedReadOp::create(builder, dependency.getLoc(),
                                            processContext, dependency);
    }
    reportResult(builder, processContext, *converted);
    FailureOr<Value> observed = bindObserver(rhs, dynamicDependencies);
    if (failed(observed))
      return failure();
    auto binding = observed->getDefiningOp<sim::SimObserverBindOp>();
    if (!binding)
      return failure();
    // A subroutine can read sampled values, which are no dependencies here:
    // materializeSampledWakeups adds them to the wait of the evaluator.
    bool hasCall = false, callsSubroutine = false;
    rhs->walk([&](semantic::SVCallExpressionOp call) {
      hasCall = true;
      callsSubroutine |= !call.getIsSystemCall();
    });
    if (reportsManagedReads || !binding.getDependencies().empty() ||
        callsSubroutine || !releaseEpochs.empty()) {
      auto nodeID = override->getAttrOfType<IntegerAttr>("node_id");
      auto parentHierarchy =
          sim::get<sim::metadata::HierarchicalName>(function);
      if (!nodeID || !parentHierarchy)
        return emitError(location)
                   << "dynamic override has no stable source identity",
               failure();
      std::string identity =
          (Twine(parentHierarchy.getValue()) + ".$override." +
           Twine(nodeID.getValue().getZExtValue()))
              .str();
      uint64_t evaluatorCodeUnitID =
          getOutlinedUseID(stableCodeUnitID(identity), identity);
      uint64_t scopeID = getCodeUnit().scopeID;
      MLIRContext *context = function.getContext();
      OpBuilder declarationBuilder = getOutlineBuilder();
      sim::SimCodeUnitDeclOp::create(
          declarationBuilder, location, evaluatorCodeUnitID, scopeID,
          sim::EntryKind::Fork, declarationBuilder.getStringAttr(identity),
          declarationBuilder.getStringAttr("dynamic override evaluator"),
          declarationBuilder.getUnitAttr());
      OpBuilder outlineBuilder = getOutlineBuilder(/*after=*/true);
      // For packed and real inputs, a call can start its evaluator with a
      // comparison against the values left by the call (4.9.2, 10.6).
      // A handle can stay the same when the value behind it changes.
      const bool prime =
          reportsManagedReads ||
          llvm::any_of(binding.getDependencies(), [](Value value) {
            Type type;
            if (auto ref = dyn_cast<sim::RefType>(value.getType()))
              type = ref.getElementType();
            else if (auto net = dyn_cast<sim::NetType>(value.getType()))
              type = net.getElementType();
            return !type ||
                   (!sim::getPackedWidth(type) && !isa<FloatType>(type));
          });
      const bool compare = !prime && hasCall;
      // The expression and its wait usually use the same references (10.6).
      // Keep one copy of each in the process frame.
      SmallVector<Value> spawnOperands{processContext};
      for (const OverrideTarget &target : targets)
        spawnOperands.push_back(target.handle);
      llvm::SmallDenseMap<Value, unsigned> arguments;
      for (Value operand : binding.getValues())
        if (arguments.try_emplace(operand, spawnOperands.size()).second)
          spawnOperands.push_back(operand);
      if (compare) {
        SmallVector<Value> watched(binding.getDependencies());
        for (int64_t epoch : releaseEpochs)
          watched.push_back(getContextStorage(epoch, builder.getI64Type()));
        for (Value reference : watched) {
          FailureOr<Value> earlier = loadReference(reference, location);
          if (failed(earlier))
            return failure();
          spawnOperands.push_back(*earlier);
        }
      }
      SmallVector<Type> inputs(ValueRange(spawnOperands).getTypes());
      SmallVector<DictionaryAttr> argumentAttrs{
          captureMetadata(outlineBuilder, sim::CaptureKind::Context)};
      argumentAttrs.append(
          inputs.size() - 1,
          captureMetadata(outlineBuilder, sim::CaptureKind::Formal));
      SmallVector<NamedAttribute> attributes{
          outlineBuilder.getNamedAttr(
              "code_unit_id",
              outlineBuilder.getI64IntegerAttr(evaluatorCodeUnitID)),
          outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
          outlineBuilder.getNamedAttr("home_region",
                                      function.getHomeRegionAttr()),
          outlineBuilder.getNamedAttr("domain", function.getDomainAttr()),
          sim::named<sim::metadata::HierarchicalName>(
              outlineBuilder.getStringAttr(identity))};
      sim::SimFuncOp evaluator = sim::SimFuncOp::create(
          outlineBuilder, location, identity,
          FunctionType::get(context, inputs, TypeRange{}), sim::EntryKind::Fork,
          attributes, argumentAttrs);
      inheritProceduralRegion(evaluator);
      SymbolTable::setSymbolVisibility(evaluator,
                                       SymbolTable::Visibility::Private);
      if (prime) {
        // The statement has already evaluated its right-hand side (4.9.2,
        // 10.6). Arm the wait before the caller continues. This excludes the
        // function's own writes but catches even a change in the next
        // statement.
        schedule::set<schedule::Field::DetachedControls>(evaluator,
                                                         builder.getUnitAttr());
        schedule::set<schedule::Field::PrimeOnSpawn>(evaluator,
                                                     builder.getUnitAttr());
      }
      Block &entry = evaluator.getBody().front();
      Block *update = new Block();
      evaluator.getBody().push_back(update);
      Block *wait = update;
      OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
      SmallVector<Value> watchedEpochs;
      for (int64_t epoch : releaseEpochs)
        watchedEpochs.push_back(sim::SimContextStorageOp::create(
            entryBuilder, location,
            sim::RefType::get(context, builder.getI64Type()),
            entry.getArgument(0), epoch));
      SmallVector<Value> localDependencies;
      for (Value dependency : binding.getDependencies())
        localDependencies.push_back(
            entry.getArgument(arguments.lookup(dependency)));
      llvm::append_range(localDependencies, watchedEpochs);
      if (compare || prime) {
        wait = new Block();
        evaluator.getBody().push_back(wait);
      }
      if (compare) {
        OpBuilder::InsertionGuard guard(builder);
        llvm::SaveAndRestore change(comparesForChange, true);
        builder.setInsertionPointToEnd(&entry);
        Value unchanged = arith::ConstantIntOp::create(builder, location, 1, 1);
        for (auto [reference, earlier] : llvm::zip_equal(
                 localDependencies,
                 entry.getArguments().take_back(localDependencies.size()))) {
          FailureOr<Value> now = loadReference(reference, location);
          if (failed(now))
            return failure();
          FailureOr<Value> same =
              conditionalEqual(earlier, *now, now->getType(), location,
                               /*caseEquality=*/true);
          if (failed(same))
            return failure();
          unchanged =
              arith::AndIOp::create(builder, location, unchanged, *same);
        }
        cf::CondBranchOp::create(builder, location, unchanged, wait, update);
      } else {
        cf::BranchOp::create(entryBuilder, location, wait);
      }

      OpBuilder updateBuilder = OpBuilder::atBlockEnd(update);
      SmallVector<Value> callOperands{entry.getArgument(0)};
      for (Value capture : binding.getCaptures())
        callOperands.push_back(entry.getArgument(arguments.lookup(capture)));
      Type observedType = cast<sim::ObserverType>(binding.getResult().getType())
                              .getResultType();
      if (reportsManagedReads)
        sim::SimObserverReadsBeginOp::create(updateBuilder, location,
                                             entry.getArgument(0));
      Value current = sim::SimCallOp::create(
                          updateBuilder, location, TypeRange{observedType},
                          binding.getEvaluatorAttr(), callOperands, ArrayAttr{},
                          ArrayAttr{})
                          .getResult(0);
      reportResult(updateBuilder, entry.getArgument(0), current);
      if (current.getType() != *overrideValueType)
        return emitError(location)
                   << "dynamic override evaluator result type changed from "
                   << *overrideValueType << " to " << current.getType(),
               failure();
      current = sim::cloneSequentialValue(updateBuilder, location, current);
      FailureOr<SmallVector<Value>> currentParts =
          splitOverrideValue(updateBuilder, current);
      if (failed(currentParts))
        return failure();
      Value owner =
          sim::SimProcessCurrentOp::create(updateBuilder, location).getResult();
      for (auto [index, part] : llvm::enumerate(*currentParts))
        sim::SimDynamicOverrideOp::create(
            updateBuilder, location, entry.getArgument(index + 1), part, owner,
            updateBuilder.getBoolAttr(isAssign),
            updateBuilder.getBoolAttr(false));
      if (wait != update) {
        cf::BranchOp::create(updateBuilder, location, wait);
        updateBuilder.setInsertionPointToEnd(wait);
      }
      for (Value &local : localDependencies)
        if (isa<sim::EventType>(local.getType()))
          local = sim::SimManagedWatchOp::create(
              updateBuilder, location, sim::ManagedWatchType::get(context),
              local, sim::ManagedWatchKind::Event);
      if (llvm::any_of(localDependencies, [](Value dependency) {
            return isa<sim::ArgumentRefType>(dependency.getType());
          })) {
        // A method can bind a ref static formal to different variables on
        // different calls. Resolve the actual when arming the wait (13.5.2).
        OpBuilder::InsertionGuard guard(builder);
        builder.setInsertionPointToEnd(wait);
        emitReportedReadsWait(localDependencies, update);
      } else {
        // A managed wait takes the reads of the evaluation that just finished,
        // first in the caller and then in this process (10.6).
        if (reportsManagedReads)
          localDependencies.push_back(
              sim::SimManagedWatchNullOp::create(updateBuilder, location));
        SmallVector<int32_t> dependencyEdges(
            localDependencies.size(),
            static_cast<int32_t>(sim::EdgeKind::Change));
        Operation *suspend = nullptr;
        if (localDependencies.empty())
          suspend = sim::SimSuspendForeverOp::create(
              updateBuilder, location, ValueRange{},
              schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, update);
        else if (localDependencies.size() == 1)
          suspend = sim::SimSuspendChangeOp::create(
              updateBuilder, location, localDependencies.front(), ValueRange{},
              schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, update);
        else
          suspend = sim::SimSuspendAnyOp::create(
              updateBuilder, location, localDependencies,
              updateBuilder.getDenseI32ArrayAttr(dependencyEdges),
              schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, update);
        // The evaluator does not wait while it runs, so that a function whose
        // variable the expression depends on may write it (IEEE 1800-2023 4.3).
        if (callsSubroutine && !localDependencies.empty())
          schedule::set<schedule::metadata::proceduralEventWait>(
              suspend, builder.getUnitAttr());
        if (!localDependencies.empty() && watchesRealType(localDependencies) &&
            (sim::containsRealType(*overrideValueType) ||
             observesRealBits(rhs)))
          ::talos::schedule::set<schedule::metadata::realBitsWait>(
              suspend, updateBuilder.getUnitAttr());
      }
      sim::mark<sim::metadata::Lowered>(evaluator);

      Value ownerProcess =
          sim::SimSpawnOp::create(builder, location, evaluator.getSymNameAttr(),
                                  spawnOperands, ArrayAttr{}, ArrayAttr{})
              .getProcess();
      Value initial = cloneSequentialValue(*converted, location);
      FailureOr<SmallVector<Value>> initialParts =
          splitOverrideValue(builder, initial);
      if (failed(initialParts))
        return failure();
      for (auto [target, part] : llvm::zip_equal(targets, *initialParts))
        sim::SimDynamicOverrideOp::create(
            builder, location, target.handle, part, ownerProcess,
            builder.getBoolAttr(isAssign), builder.getBoolAttr(true));
      binding.erase();
      return success();
    }
    binding.erase();
    FailureOr<SmallVector<Value>> parts =
        splitOverrideValue(builder, *converted);
    if (failed(parts))
      return failure();
    for (auto [target, part] : llvm::zip_equal(targets, *parts))
      sim::SimOverrideOp::create(builder, location, target.handle, part,
                                 builder.getBoolAttr(isAssign));
    return success();
  }
  if (auto release = dyn_cast<semantic::SVProceduralDeassignStatementOp>(op)) {
    if (children.size() != 1) {
      unsupported(op) << " (procedural release/deassign arity)";
      return failure();
    }
    Operation *lhs = children.front();
    bool isAssign = !release.getIsRelease();
    SmallVector<Value> targets;
    SmallVector<Operation *> targetNodes;
    std::function<LogicalResult(Operation *)> collectTarget =
        [&](Operation *node) -> LogicalResult {
      if (isa<semantic::SVConcatenationExpressionOp>(node)) {
        for (Operation *child : getChildren(node))
          if (failed(collectTarget(child)))
            return failure();
        return success();
      }
      bool selected = isa<semantic::SVElementSelectExpressionOp,
                          semantic::SVRangeSelectExpressionOp>(node);
      if (!isa<semantic::SVNamedValueExpressionOp,
               semantic::SVHierarchicalValueExpressionOp>(node) &&
          !selected) {
        emitError(getSemanticLocation(node))
            << "release and deassign require whole variables, whole built-in "
               "nets, constant built-in net selects, or a concatenation of "
               "those targets";
        return failure();
      }
      auto rejectPart = [&] {
        return emitError(getSemanticLocation(node))
               << "release cannot name a part of a variable or of a modport "
                  "expression";
      };
      // The operands of a modport expression can be variables and nets.
      if (selected && getSelectedAggregate(node))
        return rejectPart();
      FailureOr<Value> target = lowerOverrideTarget(node);
      if (failed(target))
        return failure();
      if (selected && !isa<sim::NetType>((*target).getType()))
        return rejectPart();
      auto referenceType = dyn_cast<sim::RefType>((*target).getType());
      auto managedType = dyn_cast<sim::ManagedRefType>((*target).getType());
      auto netType = dyn_cast<sim::NetType>((*target).getType());
      if ((!referenceType && !managedType && !netType) ||
          ((referenceType || netType) &&
           !isStaticallyAllocatedOverrideTarget(*target))) {
        emitError(getSemanticLocation(node))
            << "release and deassign require statically allocated storage; "
               "object properties use managed storage";
        return failure();
      }
      if (isAssign && netType) {
        emitError(getSemanticLocation(node))
            << "deassign requires variable targets";
        return failure();
      }
      Type elementType = referenceType ? referenceType.getElementType()
                         : managedType ? managedType.getElementType()
                                       : netType.getElementType();
      if (!getOverrideBitWidth(elementType)) {
        emitError(getSemanticLocation(node))
            << "release and deassign require fixed executable storage";
        return failure();
      }
      if (isAssign)
        setReleaseOwner(node, 0);
      else
        releaseReevaluatedBits(*target, node);
      targets.push_back(*target);
      targetNodes.push_back(node);
      return success();
    };
    if (failed(collectTarget(lhs)) || targets.empty())
      return failure();
    for (Value target : targets)
      sim::SimReleaseOverrideOp::create(builder, location, target, isAssign,
                                        /*reevaluated=*/false);
    if (!isAssign)
      for (Operation *node : targetNodes)
        advanceReleaseEpochs(node);
    return success();
  }
  if (auto block = dyn_cast<semantic::SVBlockStatementOp>(op)) {
    return lowerBlock(block);
  }
  if (isa<semantic::SVStatementListOp>(op))
    return lowerSequence(children);
  if (isa<semantic::SVTimedStatementOp>(op)) {
    if (children.size() != 2) {
      unsupported(op) << " (timed statement arity)";
      return failure();
    }
    return lowerTiming(children[0], children[1]);
  }
  if (auto wait = dyn_cast<semantic::SVWaitStatementOp>(op))
    return lowerWait(wait);
  if (auto waitOrder = dyn_cast<semantic::SVWaitOrderStatementOp>(op)) {
    int64_t eventCount = waitOrder.getEventCount();
    size_t actionCount = static_cast<size_t>(waitOrder.getHasSuccessAction()) +
                         static_cast<size_t>(waitOrder.getHasFailureAction());
    if (eventCount <= 0 || static_cast<uint64_t>(eventCount) > UINT32_MAX ||
        children.size() != static_cast<uint64_t>(eventCount) + actionCount) {
      unsupported(op) << " (wait_order child inventory)";
      return failure();
    }

    SmallVector<Value> events;
    events.reserve(eventCount);
    for (Operation *eventNode : ArrayRef(children).take_front(eventCount)) {
      FailureOr<Value> event = lowerExpression(eventNode);
      if (failed(event))
        return failure();
      if (!isa<sim::EventType>((*event).getType())) {
        emitError(getSemanticLocation(eventNode))
            << "wait_order operand is not an event handle";
        return failure();
      }
      events.push_back(*event);
    }

    Block *resumed = addBlock();
    Block *successBlock = addBlock();
    Block *failureBlock = addBlock();
    Block *done = addBlock();
    sim::SimSuspendEventOrderOp::create(
        builder, location, events,
        builder.getI32IntegerAttr(static_cast<int32_t>(eventCount)),
        schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, resumed);

    setCurrent(resumed);
    Value failedWait =
        sim::SimWaitOrderFailedOp::create(builder, location).getResult();
    cf::CondBranchOp::create(builder, location, failedWait, failureBlock,
                             ValueRange{}, successBlock, ValueRange{});

    size_t nextAction = static_cast<size_t>(eventCount);
    setCurrent(successBlock);
    if (waitOrder.getHasSuccessAction() &&
        failed(lowerStatement(children[nextAction++])))
      return failure();
    emitBranch(done);

    setCurrent(failureBlock);
    if (waitOrder.getHasFailureAction()) {
      if (failed(lowerStatement(children[nextAction++])))
        return failure();
    } else if (failed(
                   emitDefaultAssertionFailure(op, location, "wait_order"))) {
      // IEEE 1800-2023 15.5.4: without a fail statement the default action is
      // $error, and scheduling continues.
      return failure();
    }
    emitBranch(done);
    setCurrent(done);
    return success();
  }
  if (isa<semantic::SVWaitForkStatementOp>(op)) {
    Block *continuation = addBlock();
    sim::SimSuspendChildrenOp::create(builder, location, ValueRange{},
                                      schedule::ContinuationSiteAttr{},
                                      sim::EventRegionAttr{}, continuation);
    setCurrent(continuation);
    return success();
  }
  if (isa<semantic::SVDisableForkStatementOp>(op)) {
    sim::SimDisableChildrenOp::create(builder, location);
    return success();
  }
  if (auto disable = dyn_cast<semantic::SVDisableStatementOp>(op))
    return lowerDisable(disable);
  if (auto trigger = dyn_cast<semantic::SVEventTriggerStatementOp>(op))
    return lowerEventTrigger(trigger);
  if (auto conditional = dyn_cast<semantic::SVConditionalStatementOp>(op))
    return lowerConditional(conditional);
  if (auto caseStatement = dyn_cast<semantic::SVCaseStatementOp>(op))
    return lowerCase(caseStatement);
  if (auto patternCase = dyn_cast<semantic::SVPatternCaseStatementOp>(op))
    return lowerPatternCase(patternCase);
  if (auto randCase = dyn_cast<semantic::SVRandCaseStatementOp>(op))
    return lowerRandCase(randCase);
  if (auto randSequence = dyn_cast<semantic::SVRandSequenceStatementOp>(op))
    return lowerRandSequence(randSequence);
  if (isa<semantic::SVWhileLoopStatementOp>(op))
    return lowerWhile(op);
  if (isa<semantic::SVDoWhileLoopStatementOp>(op))
    return lowerDoWhile(op);
  if (auto forLoop = dyn_cast<semantic::SVForLoopStatementOp>(op))
    return lowerFor(forLoop);
  if (isa<semantic::SVForeverLoopStatementOp>(op))
    return lowerForever(op);
  if (auto foreach = dyn_cast<semantic::SVForeachLoopStatementOp>(op))
    return lowerForeach(foreach);
  if (isa<semantic::SVRepeatLoopStatementOp>(op))
    return lowerRepeat(op);
  if (isa<semantic::SVBreakStatementOp>(op)) {
    if (loopTargets.empty() ||
        (!randSequenceContexts.empty() &&
         loopTargets.size() == randSequenceContexts.back().loopDepth)) {
      if (randSequenceContexts.empty()) {
        emitError(location) << "break is not nested in a loop or randsequence";
        return failure();
      }
      for (size_t index = randSequenceProductionReturns.size();
           index > randSequenceContexts.back().productionDepth; --index)
        if (failed(copyRandSequenceOutputs(
                randSequenceProductionReturns[index - 1], location)))
          return failure();
      emitControlLeaves(randSequenceContexts.back().controlDepth, location);
      if (!expectActions.empty() &&
          expectActions.back().randSequenceDepth == randSequenceContexts.size())
        moveToRegion(expectActions.back().monitorProcess, {}, location);
      cf::BranchOp::create(builder, location,
                           randSequenceContexts.back().breakTarget);
      setCurrent(addBlock());
      return success();
    }
    emitVPIFrameLeaves(loopTargets.back().vpiFrameDepth, location);
    emitControlLeaves(loopTargets.back().controlDepth, location);
    if (!expectActions.empty() &&
        expectActions.back().loopDepth == loopTargets.size())
      moveToRegion(expectActions.back().monitorProcess, {}, location);
    cf::BranchOp::create(builder, location, loopTargets.back().breakTarget);
    setCurrent(addBlock());
    return success();
  }
  if (isa<semantic::SVContinueStatementOp>(op)) {
    if (loopTargets.empty()) {
      emitError(location) << "continue is not nested in a loop";
      return failure();
    }
    emitVPIFrameLeaves(loopTargets.back().vpiFrameDepth, location);
    emitControlLeaves(loopTargets.back().controlDepth, location);
    if (!expectActions.empty() &&
        expectActions.back().loopDepth == loopTargets.size())
      moveToRegion(expectActions.back().monitorProcess, {}, location);
    cf::BranchOp::create(builder, location, loopTargets.back().continueTarget,
                         loopTargets.back().continueOperands);
    setCurrent(addBlock());
    return success();
  }
  if (isa<semantic::SVReturnStatementOp>(op)) {
    if (!randSequenceProductionReturns.empty()) {
      auto &production = randSequenceProductionReturns.back();
      if (children.size() != (production.resultReference ? 1u : 0u)) {
        emitError(location)
            << "randsequence return must match the production return type";
        return failure();
      }
      if (production.resultReference) {
        FailureOr<Value> result = lowerExpression(children.front());
        if (failed(result))
          return failure();
        Type resultType = getReferenceElementType(production.resultReference);
        FailureOr<Value> converted = convert(
            *result, resultType, isSignedNode(children.front()), location);
        if (failed(converted) ||
            failed(storeReference(production.resultReference, *converted,
                                  location)))
          return failure();
      }
      emitControlLeaves(production.controlDepth, location);
      if (!expectActions.empty() && expectActions.back().productionDepth ==
                                        randSequenceProductionReturns.size())
        moveToRegion(expectActions.back().monitorProcess, {}, location);
      cf::BranchOp::create(builder, location, production.target);
      setCurrent(addBlock());
      return success();
    }
    std::optional<Value> result;
    bool resultSigned = false;
    if (!children.empty()) {
      FailureOr<Value> value = lowerExpression(children.front());
      if (failed(value))
        return failure();
      result = *value;
      resultSigned = isSignedNode(children.front());
    }
    emitControlLeaves(0, location);
    if (!expectActions.empty())
      moveToRegion(expectActions.back().monitorProcess, {}, location);
    if (failed(emitFunctionReturn(location, result, resultSigned)))
      return failure();
    setCurrent(addBlock());
    return success();
  }
  // Formal declarations are represented solely by entry block arguments;
  // automatic variable declarations were materialized from frozen bindings.
  if (auto declaration = dyn_cast<semantic::SVVariableDeclStatementOp>(op))
    return lowerVariableDeclaration(declaration);
  if (isa<semantic::SVFormalArgumentSymbolOp, semantic::SVVariableSymbolOp>(op))
    return success();
  if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(op))
    return lowerPortConnection(connection);

  // An expression used directly as a statement, or an unrecognized node, for
  // which lowerExpression emits the same diagnostic.
  return success(succeeded(lowerExpression(op)));
}

LogicalResult UnitLowering::lower(ArrayRef<Operation *> roots) {
  if (failed(lowerRoots(roots)))
    return failure();
  return materializeProceduralAssertionFlushPoints();
}

Value UnitLowering::loadDeferredAssertionEpoch(OpBuilder &builder,
                                               Location location, Value context,
                                               uint64_t storage) {
  Type type = builder.getI32Type();
  Value epoch = sim::SimContextStorageOp::create(
      builder, location, sim::RefType::get(builder.getContext(), type), context,
      storage);
  return sim::SimRefLoadOp::create(builder, location, type, epoch);
}

Value UnitLowering::armDeferredAssertionEpoch(OpBuilder &builder,
                                              Location location, Value context,
                                              uint64_t storage) {
  Type type = builder.getI32Type();
  Value epoch = sim::SimContextStorageOp::create(
      builder, location, sim::RefType::get(builder.getContext(), type), context,
      storage);
  Value current = sim::SimRefLoadOp::create(builder, location, type, epoch);
  Value armed = arith::OrIOp::create(
      builder, location, current,
      arith::ConstantOp::create(builder, location, type,
                                builder.getI32IntegerAttr(1)));
  sim::SimRefStoreOp::create(builder, location, armed, epoch);
  return armed;
}

/// IEEE 1800-2023 16.14.6.2 and 16.4.2: a process reaches a procedural or
/// deferred assertion flush point when it resumes from an event control or
/// wait statement, when an always_comb or always_latch resumes on a
/// dependency, and when its outermost scope is disabled (16.14.6.4, 16.4.4).
/// Advance each queue epoch on every such edge, so a pending report queued
/// before it does not mature. A delay, a join, and a blocking task call do
/// not flush the queue.
LogicalResult UnitLowering::materializeProceduralAssertionFlushPoints() {
  if (!proceduralAssertionEpoch && !deferredAssertionEpoch &&
      llvm::none_of(conditionTests, [](const ConditionTest &test) {
        return test.flushesQueue;
      }))
    return success();
  auto emitFlush = [&](OpBuilder &flushBuilder, Location location,
                       Value queue) {
    Value epoch = sim::SimRefLoadOp::create(flushBuilder, location,
                                            flushBuilder.getI64Type(), queue);
    Value one = arith::ConstantOp::create(flushBuilder, location,
                                          flushBuilder.getI64Type(),
                                          flushBuilder.getI64IntegerAttr(1));
    Value next = arith::AddIOp::create(flushBuilder, location, epoch, one);
    sim::SimRefStoreOp::create(flushBuilder, location, next, queue);
  };
  // A pending report sets the epoch's low bit (armDeferredAssertionEpoch); a
  // flush advances an odd epoch to the next even value. Most resumptions find
  // no report and only test the bit.
  auto deferredEpochReference = [&](OpBuilder &flushBuilder,
                                    Location location) -> Value {
    Value context = function.getBody().front().getArgument(0);
    return sim::SimContextStorageOp::create(
        flushBuilder, location,
        sim::RefType::get(function.getContext(), flushBuilder.getI32Type()),
        context, *deferredAssertionEpoch);
  };
  auto emitDeferredFlush = [&](OpBuilder &flushBuilder, Location location) {
    Type type = flushBuilder.getI32Type();
    Value storage = deferredEpochReference(flushBuilder, location);
    Value epoch =
        sim::SimRefLoadOp::create(flushBuilder, location, type, storage);
    Value one = arith::ConstantOp::create(flushBuilder, location, type,
                                          flushBuilder.getI32IntegerAttr(1));
    Value armed = arith::AndIOp::create(flushBuilder, location, epoch, one);
    Value next = arith::AddIOp::create(flushBuilder, location, epoch, armed);
    sim::SimRefStoreOp::create(flushBuilder, location, next, storage);
  };
  // Flushes on the edge to `successor` alone; its block may have other
  // predecessors.
  auto flushEdge = [&](Operation *terminator, unsigned successor,
                       bool procedural) {
    Location location = terminator->getLoc();
    Block *target = terminator->getSuccessor(successor);
    Block *flush = new Block;
    function.getBody().getBlocks().insert(target->getIterator(), flush);
    for (BlockArgument argument : target->getArguments())
      flush->addArgument(argument.getType(), argument.getLoc());
    OpBuilder flushBuilder = OpBuilder::atBlockEnd(flush);
    if (procedural)
      emitFlush(flushBuilder, location, proceduralAssertionEpoch);
    if (deferredAssertionEpoch) {
      Type type = flushBuilder.getI32Type();
      Value storage = deferredEpochReference(flushBuilder, location);
      Value epoch =
          sim::SimRefLoadOp::create(flushBuilder, location, type, storage);
      Value one = arith::ConstantOp::create(flushBuilder, location, type,
                                            flushBuilder.getI32IntegerAttr(1));
      Value armed = arith::CmpIOp::create(
          flushBuilder, location, arith::CmpIPredicate::ne,
          arith::AndIOp::create(flushBuilder, location, epoch, one),
          arith::ConstantOp::create(flushBuilder, location, type,
                                    flushBuilder.getI32IntegerAttr(0)));
      Block *bump = new Block;
      function.getBody().getBlocks().insert(target->getIterator(), bump);
      cf::CondBranchOp::create(flushBuilder, location, armed, bump,
                               ValueRange{}, target, flush->getArguments());
      flushBuilder.setInsertionPointToStart(bump);
      Value next = arith::AddIOp::create(flushBuilder, location, epoch, one);
      sim::SimRefStoreOp::create(flushBuilder, location, next, storage);
    }
    cf::BranchOp::create(flushBuilder, location, target, flush->getArguments());
    terminator->setSuccessor(flush, successor);
  };
  // IEEE 1800-2023 9.4.3, 16.4.2: a wait statement stays blocked until its
  // condition is true, so a test that fails has resumed nothing, and neither
  // has the first test, before any suspension.
  for (const ConditionTest &wait : conditionTests) {
    nonFlushingSuspensions.insert(wait.suspension);
    if (!proceduralAssertionEpoch && !deferredAssertionEpoch &&
        !wait.flushesQueue)
      continue;
    Block *test = wait.suspension->getSuccessor(0);
    Location location = wait.suspension->getLoc();
    Value suspended = test->addArgument(builder.getI1Type(), location);
    SmallVector<BlockOperand *> edges;
    for (BlockOperand &edge : test->getUses())
      edges.push_back(&edge);
    for (BlockOperand *edge : edges) {
      Operation *source = edge->getOwner();
      OpBuilder edgeBuilder(source);
      cast<BranchOpInterface>(source)
          .getSuccessorOperands(edge->getOperandNumber())
          .append(arith::ConstantOp::create(
                      edgeBuilder, location,
                      edgeBuilder.getBoolAttr(source == wait.suspension))
                      .getResult());
    }
    Block *ended = new Block, *resumed = new Block;
    Block *body = wait.decision->getSuccessor(0);
    for (Block *block : {ended, resumed})
      function.getBody().getBlocks().insert(body->getIterator(), block);
    OpBuilder endBuilder = OpBuilder::atBlockEnd(ended);
    cf::CondBranchOp::create(endBuilder, location, suspended, resumed,
                             ValueRange{}, body, ValueRange{});
    endBuilder.setInsertionPointToEnd(resumed);
    if (wait.flushesQueue)
      sim::SimDeferredFlushOp::create(endBuilder, location);
    auto resume = cf::BranchOp::create(endBuilder, location, body);
    wait.decision->setSuccessor(ended, 0);
    if (proceduralAssertionEpoch || deferredAssertionEpoch)
      flushEdge(resume, 0, static_cast<bool>(proceduralAssertionEpoch));
  }
  SmallVector<std::pair<Operation *, bool>> resumptions;
  function.walk([&](Operation *operation) {
    if (nonFlushingSuspensions.contains(operation))
      return;
    bool procedural = proceduralAssertionEpoch &&
                      isa<sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp,
                          sim::SimSuspendEdgeIffOp, sim::SimSuspendAnyOp,
                          sim::SimSuspendEventOp, sim::SimSuspendEventOrderOp,
                          sim::SimSuspendObserveOp>(operation);
    // The same resumptions as the runtime's deferred report flush, including
    // a clocking event. A wait fork suspends only for a live child (9.6.1),
    // which the runtime alone knows; it schedules every such process and
    // flushes the reports itself.
    bool deferred =
        deferredAssertionEpoch &&
        isa<sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp,
            sim::SimSuspendEdgeIffOp, sim::SimSuspendAnyOp,
            sim::SimSuspendClockSetOp, sim::SimSuspendEventOp,
            sim::SimSuspendEventOrderOp, sim::SimSuspendObserveOp>(operation);
    if (procedural || deferred)
      resumptions.push_back({operation, procedural});
  });
  for (auto [suspension, procedural] : resumptions)
    flushEdge(suspension, 0, procedural);
  // Such a disable flushes the deferred queue (16.4.4) in a process that only
  // the runtime can observe. Keep these reports on its process queue.
  if (externallyDisabledOutermostEnter)
    for (Operation *enqueue : deferredEpochEnqueues)
      sim::remove<sim::metadata::DeferredEpochStorage>(enqueue);
  for (Operation *disable : outermostScopeDisables) {
    OpBuilder flushBuilder(disable);
    if (proceduralAssertionEpoch)
      emitFlush(flushBuilder, disable->getLoc(), proceduralAssertionEpoch);
    if (deferredAssertionEpoch)
      emitDeferredFlush(flushBuilder, disable->getLoc());
  }
  return success();
}

Value UnitLowering::getAssertionEpoch(IntegerAttr storage, Location location) {
  Block &entry = function.getBody().front();
  OpBuilder entryBuilder = OpBuilder::atBlockBegin(&entry);
  return sim::SimContextStorageOp::create(
      entryBuilder, location,
      sim::RefType::get(function.getContext(), entryBuilder.getI64Type()),
      entry.getArgument(0), storage.getValue().getZExtValue());
}

LogicalResult UnitLowering::lowerRoots(ArrayRef<Operation *> roots) {
  if (invalidBindings)
    return failure();
  for (Operation *root : roots)
    root->walk([&](semantic::SVBlockStatementOp block) {
      auto path = block.getBlockPathAttr();
      auto targetID = sim::get<sim::metadata::ControlTargetId>(block);
      SmallVector<Operation *> contents = getChildren(block);
      if (path && targetID && contents.size() == 1 && isAssertionLabel(block) &&
          isa<semantic::SVImmediateAssertionStatementOp>(contents.front()))
        assertionControlIDs[path.getValue()] =
            targetID.getValue().getZExtValue();
      auto concurrent =
          contents.size() == 1
              ? dyn_cast<semantic::SVConcurrentAssertionStatementOp>(
                    contents.front())
              : semantic::SVConcurrentAssertionStatementOp{};
      if (path && concurrent && concurrent.getIsProcedural().value_or(false) &&
          sim::has<sim::metadata::AssertionEpochStorage>(block))
        proceduralAssertionLabels[concurrent] = path.getValue();
    });
  setCurrent(&function.getBody().front());
  // Preparation materializes an implicit base-constructor call ahead of the
  // derived constructor's roots. Like any call it may latch termination.
  if (sim::has<sim::metadata::Constructor>(function) &&
      llvm::any_of(function.getBody().front(),
                   [](Operation &op) {
                     return isa<sim::SimCallOp, sim::SimClassDirectCallOp>(op);
                   }) &&
      failed(emitTerminationPoll(function.getLoc())))
    return failure();
  auto functionCoveragePoint = cov::get<cov::LinePointIndex>(function);
  if (sim::has<sim::metadata::TimingCheckCoordinator>(function))
    return lowerSystemTimingCheck(roots);
  if (sim::has<sim::metadata::SequenceEndpointMonitor>(function))
    return lowerSequenceEndpointMonitor(roots);
  if (sim::has<sim::metadata::ClockingEventMonitor>(function))
    return lowerClockingEventMonitor(roots);
  sim::EntryKind entryKind = function.getEntryKind();
  auto blockEventTargetID = cov::get<cov::BlockEventTargetId>(function);
  if (blockEventTargetID) {
    if ((entryKind != sim::EntryKind::Task &&
         entryKind != sim::EntryKind::Function) ||
        !blockEventTargetID.getValue().isStrictlyPositive()) {
      function.emitError(
          "coverage block-event target must be a task or function with a "
          "positive stable identity");
      return failure();
    }
  }
  bool loopsForever = entryKind == sim::EntryKind::Always ||
                      entryKind == sim::EntryKind::AlwaysComb ||
                      entryKind == sim::EntryKind::AlwaysFF ||
                      entryKind == sim::EntryKind::AlwaysLatch ||
                      entryKind == sim::EntryKind::Continuous ||
                      entryKind == sim::EntryKind::PortInput ||
                      entryKind == sim::EntryKind::PortOutput;
  if (functionCoveragePoint && !loopsForever) {
    Value context = function.getBody().front().getArgument(0);
    Value enabled = arith::ConstantOp::create(builder, function.getLoc(),
                                              builder.getI1Type(),
                                              builder.getBoolAttr(true));
    sim::SimCoveragePointHitOp::create(builder, function.getLoc(), context,
                                       enabled, functionCoveragePoint);
  }
  // IEEE 1800-2023 10.6.2: a release evaluates only a continuous assignment
  // again. always_comb and always_latch make procedural assignments, so the
  // variable keeps the forced value until the next one.
  continuousStore = entryKind == sim::EntryKind::Continuous ||
                    entryKind == sim::EntryKind::PortInput ||
                    entryKind == sim::EntryKind::PortOutput;
  if (entryKind == sim::EntryKind::Observer) {
    if (roots.size() != 1) {
      function.emitError("observer entry requires one expression root");
      return failure();
    }
    if (parseObserverResult(sim::get<sim::metadata::ObserverResult>(function)) ==
        ObserverResult::NetDelay) {
      runtimePropagationControl = roots.front();
      auto effective = lowerRuntimePropagationDelays();
      if (failed(effective))
        return failure();
      Location loc = function.getLoc();
      Type resultType = function.getFunctionType().getResult(0);
      auto decay = sim::get<sim::metadata::RuntimeChargeDecay>(function);
      bool defaultDecay =
          decay && getChildren(runtimePropagationControl).size() < 3;
      Value tuple;
      for (auto [index, delay] : llvm::enumerate(*effective)) {
        Value ticks;
        if (decay && index < 2 && decay.getValue())
          ticks = arith::ConstantIntOp::create(builder, loc, 0, 64);
        else if (index == 2 && defaultDecay)
          ticks = arith::ConstantIntOp::create(builder, loc, -1, 64);
        else
          ticks = sim::SimTimeTicksOp::create(builder, loc, delay);
        Value word = arith::ExtUIOp::create(builder, loc, resultType, ticks);
        if (index) {
          Value shift = arith::ConstantOp::create(
              builder, function.getLoc(), resultType,
              builder.getIntegerAttr(resultType, index * 64));
          word = arith::ShLIOp::create(builder, function.getLoc(), word, shift);
        }
        tuple = tuple ? Value(arith::OrIOp::create(builder, function.getLoc(),
                                                   tuple, word))
                      : word;
      }
      sim::SimReturnOp::create(builder, function.getLoc(), ValueRange{tuple});
      return success();
    }
    // An asynchronous assertion abort is reevaluated from the design-wide
    // Preponed plane once per time slot. Lower its observer evaluator with the
    // same sampled reads as a clocked assertion predicate; its private event
    // dependency controls when that evaluator is invoked.
    sampleAssertionValues =
        sim::has<sim::metadata::SampledObserver>(roots.front());
    if (auto monitorRules =
            sim::get<sim::metadata::TimingPathMonitorRules>(function)) {
      struct MonitorSource {
        Value input;
        Value snapshot;
        std::string snapshotPath;
        uint64_t lsb = 0;
      };
      struct MonitorRule {
        SmallVector<MonitorSource, 2> sources;
        Value pending;
        Value epoch;
        uint64_t outputLow = 0;
        uint64_t outputWidth = 0;
        uint64_t outputRootWidth = 0;
        int32_t edge = 0;
        int32_t conditionKind = 0;
        int32_t conditionGroup = 0;
        FlatSymbolRefAttr conditionEvaluator;
        SmallVector<Value, 4> conditionCaptures;
      };
      SmallVector<MonitorRule, 4> monitors;
      for (auto rule : monitorRules.getAsRange<sim::TimingPathMonitorAttr>()) {
        sim::TimingPathSelectionAttr selection = rule.getSelection();
        sim::TimingPathEdgeAttr edge = rule.getEdge();
        MonitorRule monitor;
        monitor.outputLow = selection.getOutputLow();
        monitor.outputWidth = selection.getOutputWidth();
        monitor.outputRootWidth = selection.getOutputRootWidth();
        monitor.edge = static_cast<int32_t>(edge.getIdentifier());
        monitor.pending = values.lookup(edge.getPending().getValue());
        monitor.epoch = values.lookup(edge.getEpoch().getValue());
        auto pendingRef =
            monitor.pending ? dyn_cast<sim::RefType>(monitor.pending.getType())
                            : sim::RefType{};
        auto epochRef = monitor.epoch
                            ? dyn_cast<sim::RefType>(monitor.epoch.getType())
                            : sim::RefType{};
        if (!pendingRef ||
            pendingRef.getElementType() !=
                builder.getIntegerType(monitor.outputRootWidth) ||
            !epochRef || epochRef.getElementType() != builder.getI64Type())
          return function.emitError(
              "derived procedural monitor state no longer resolves");
        for (auto [inputPath, snapshotPath, lsb] :
             llvm::zip(rule.getInputs().getAsRange<StringAttr>(),
                       rule.getSnapshots().getAsRange<StringAttr>(),
                       selection.getInputLsbs().asArrayRef())) {
          Value input = values.lookup(inputPath.getValue());
          Value snapshot = values.lookup(snapshotPath.getValue());
          if (!input || !snapshot || !isa<sim::RefType>(snapshot.getType()))
            return function.emitError(
                "derived procedural monitor source no longer resolves");
          monitor.sources.push_back({input, snapshot,
                                     snapshotPath.getValue().str(),
                                     static_cast<uint64_t>(lsb)});
        }
        if (sim::TimingPathConditionAttr condition = rule.getCondition()) {
          monitor.conditionKind = static_cast<int32_t>(condition.getKind());
          monitor.conditionGroup = static_cast<int32_t>(condition.getGroup());
        }
        if (monitor.conditionKind ==
            static_cast<int32_t>(sim::TimingPathConditionKind::If)) {
          monitor.conditionEvaluator = rule.getCondition().getEvaluator();
          ArrayAttr captures = rule.getCondition().getCaptures();
          if (!monitor.conditionEvaluator || !captures)
            return function.emitError(
                "derived procedural monitor condition has no evaluator ABI");
          for (auto capturePath : captures.getAsRange<StringAttr>()) {
            Value capture = values.lookup(capturePath.getValue());
            if (!capture)
              capture = lvalues.lookup(capturePath.getValue());
            if (!capture)
              return function.emitError(
                  "derived procedural monitor condition capture is missing");
            monitor.conditionCaptures.push_back(capture);
          }
        }
        monitors.push_back(std::move(monitor));
      }

      struct Transition {
        Value current;
        Value previous;
      };
      llvm::StringMap<Transition> transitions;
      auto readSource = [&](Value input) -> Value {
        Value current;
        if (auto ref = dyn_cast<sim::RefType>(input.getType()))
          current = sim::SimRefLoadOp::create(builder, function.getLoc(),
                                              ref.getElementType(), input);
        else if (auto net = dyn_cast<sim::NetType>(input.getType()))
          current = sim::SimNetReadOp::create(builder, function.getLoc(),
                                              net.getElementType(), input);
        if (!current || isa<IntegerType, sim::LogicType>(current.getType()))
          return current;
        FailureOr<Value> scalar = toPackedScalar(current, function.getLoc());
        return succeeded(scalar) ? *scalar : Value{};
      };
      SmallVector<Value> matchedEdges;
      SmallVector<Value> conditions;
      llvm::DenseMap<int32_t, Value> anyConditional;
      llvm::StringMap<BitTransition> classifiedEdges;
      Value knownTrue = arith::ConstantOp::create(builder, function.getLoc(),
                                                  builder.getI1Type(),
                                                  builder.getBoolAttr(true));
      for (MonitorRule &monitor : monitors) {
        Value matched = arith::ConstantOp::create(builder, function.getLoc(),
                                                  builder.getI1Type(),
                                                  builder.getBoolAttr(false));
        for (const MonitorSource &source : monitor.sources) {
          auto found = transitions.find(source.snapshotPath);
          if (found == transitions.end()) {
            Value current = readSource(source.input);
            auto snapshotRef = cast<sim::RefType>(source.snapshot.getType());
            Value previous = sim::SimRefLoadOp::create(
                builder, function.getLoc(), snapshotRef.getElementType(),
                source.snapshot);
            if (!current || current.getType() != previous.getType() ||
                source.lsb >=
                    sim::getPackedWidth(current.getType()).value_or(0))
              return function.emitError(
                  "derived procedural monitor requires a packed source");
            found = transitions
                        .try_emplace(source.snapshotPath,
                                     Transition{current, previous})
                        .first;
          }
          std::string edgeKey =
              (source.snapshotPath + ":" + Twine(source.lsb)).str();
          auto classified = classifiedEdges.find(edgeKey);
          if (classified == classifiedEdges.end())
            classified =
                classifiedEdges
                    .try_emplace(edgeKey,
                                 classifyBitTransition(
                                     builder, function.getLoc(),
                                     found->second.previous,
                                     found->second.current, source.lsb))
                    .first;
          const auto &[posedge, negedge] = classified->second;
          Value selected = monitor.edge == 1 ? posedge : negedge;
          if (monitor.edge == 0)
            selected = classifyBitChange(builder, function.getLoc(),
                                         found->second.previous,
                                         found->second.current, source.lsb);
          if (monitor.edge == 3)
            selected = arith::OrIOp::create(builder, function.getLoc(), posedge,
                                            negedge);
          matched = arith::OrIOp::create(builder, function.getLoc(), matched,
                                         selected);
        }
        matchedEdges.push_back(matched);
        Value condition = knownTrue;
        if (monitor.conditionKind == 1) {
          SmallVector<Value, 5> operands{
              function.getBody().front().getArgument(0)};
          llvm::append_range(operands, monitor.conditionCaptures);
          condition = sim::SimCallOp::create(builder, function.getLoc(),
                                             TypeRange{builder.getI1Type()},
                                             monitor.conditionEvaluator,
                                             operands, ArrayAttr{}, ArrayAttr{})
                          .getResult(0);
          Value previous = anyConditional.lookup(monitor.conditionGroup);
          anyConditional[monitor.conditionGroup] =
              previous ? arith::OrIOp::create(builder, function.getLoc(),
                                              previous, condition)
                       : condition;
        }
        conditions.push_back(condition);
      }
      Value now = sim::SimTimeNowOp::create(
          builder, function.getLoc(), builder.getI64Type(),
          function.getBody().front().getArgument(0));
      for (auto [index, monitor] : llvm::enumerate(monitors)) {
        Value condition = conditions[index];
        if (monitor.conditionKind == 2) {
          Value any = anyConditional.lookup(monitor.conditionGroup);
          condition = any ? arith::XOrIOp::create(builder, function.getLoc(),
                                                  any, knownTrue)
                          : knownTrue;
        }
        Value qualified = arith::AndIOp::create(builder, function.getLoc(),
                                                matchedEdges[index], condition);
        IntegerType maskType = builder.getIntegerType(monitor.outputRootWidth);
        APInt bits =
            APInt::getBitsSet(monitor.outputRootWidth, monitor.outputLow,
                              monitor.outputLow + monitor.outputWidth);
        Value selected = arith::SelectOp::create(
            builder, function.getLoc(), qualified,
            arith::ConstantOp::create(builder, function.getLoc(), maskType,
                                      builder.getIntegerAttr(maskType, bits)),
            arith::ConstantOp::create(builder, function.getLoc(), maskType,
                                      builder.getIntegerAttr(maskType, 0)));
        Value pending = sim::SimRefLoadOp::create(builder, function.getLoc(),
                                                  maskType, monitor.pending);
        Value epoch = sim::SimRefLoadOp::create(
            builder, function.getLoc(), builder.getI64Type(), monitor.epoch);
        Value sameEpoch = arith::CmpIOp::create(
            builder, function.getLoc(), arith::CmpIPredicate::eq, epoch, now);
        pending = arith::SelectOp::create(
            builder, function.getLoc(), sameEpoch, pending,
            arith::ConstantOp::create(builder, function.getLoc(), maskType,
                                      builder.getIntegerAttr(maskType, 0)));
        pending =
            arith::OrIOp::create(builder, function.getLoc(), pending, selected);
        // IEEE 1800-2017 30.5.3 samples path activity at the declared source
        // transition. Retaining the packed mask for this scheduler epoch lets
        // a later same-time derived wake consume that exact qualification.
        sim::SimRefStoreOp::create(builder, function.getLoc(), pending,
                                   monitor.pending);
        sim::SimRefStoreOp::create(builder, function.getLoc(), now,
                                   monitor.epoch);
      }
      for (auto &entry : transitions) {
        Value snapshot;
        for (MonitorRule &monitor : monitors)
          for (MonitorSource &source : monitor.sources)
            if (source.snapshotPath == entry.getKey()) {
              snapshot = source.snapshot;
              break;
            }
        if (snapshot)
          sim::SimRefStoreOp::create(builder, function.getLoc(),
                                     entry.getValue().current, snapshot);
      }
    }
    // The process that armed this observer evaluated each dynamic index
    // once. Subsequent samples use those same values (IEEE 1800-2023 14.15).
    auto reads = getObserverReads(roots.front());
    for (auto [ordinal, index] : llvm::enumerate(reads.indices)) {
      Value value = values.lookup(getClockingIndexPath(ordinal));
      Location loc = getSemanticLocation(index);
      if (!value)
        return emitError(loc) << "clocking input index has no capture";
      if (auto cell = dyn_cast<sim::RefType>(value.getType()))
        value = sim::SimRefLoadOp::create(builder, loc, cell.getElementType(),
                                          value);
      else if (auto box = dyn_cast<sim::DynamicArrayType>(value.getType())) {
        Value zero = arith::ConstantIntOp::create(builder, loc, 0, 64);
        value = sim::SimContainerReadOp::create(builder, loc,
                                                box.getElementType(), value,
                                                zero);
      }
      expressionCaptures[index] = value;
    }
    if (sim::has<sim::metadata::ObserverKeepsValue>(roots.front()) &&
        showsStrength(roots.front()))
      for (auto [ordinal, selector] :
           llvm::enumerate(getEffectfulSelectors(roots.front())))
        keptValues[selector] = values.lookup(getKeptSelectorPath(ordinal));
    // IEEE 1800-2023 9.4.2: an event expression or wait condition depends on
    // the managed values it reads now. Record them as the waiting process
    // does, and report each one the evaluation reads, so the wait watches the
    // objects the variables hold now rather than those they held when the
    // process suspended.
    llvm::SetVector<Value> observed;
    FailureOr<Value> result;
    {
      llvm::SaveAndRestore<llvm::SetVector<Value> *> recording(
          observedDependencies,
          sim::has<sim::metadata::ReportsManagedReads>(roots.front())
              ? &observed
              : observedDependencies);
      result = showsStrength(roots.front()) ? lowerStrengthText(roots.front())
                                            : lowerExpression(roots.front());
    }
    if (failed(result))
      return failure();
    for (Value read : observed) {
      if (!isa<sim::ManagedWatchType>(read.getType()))
        continue;
      OpBuilder::InsertionGuard guard(builder);
      builder.setInsertionPointAfterValue(read);
      sim::SimObserverManagedReadOp::create(
          builder, read.getLoc(), function.getBody().front().getArgument(0),
          read);
    }
    if (sim::has<sim::metadata::ObserverKeepsValue>(roots.front())) {
      Value latest = values.lookup(latestValuePath);
      if (!latest) {
        function.emitError("observer has no variable to keep its value in");
        return failure();
      }
      Location location = function.getLoc();
      sim::SimRefStoreOp::create(
          builder, location, cloneSequentialValue(*result, location), latest);
    }
    auto resultKind = sim::get<sim::metadata::ObserverResult>(function);
    if (!resultKind) {
      function.emitError("observer entry has no result-kind metadata");
      return failure();
    }
    std::optional<ObserverResult> parsedResult =
        parseObserverResult(resultKind);
    if (!parsedResult) {
      function.emitError() << "unknown observer result kind "
                           << resultKind.getValue().getZExtValue();
      return failure();
    }
    if (*parsedResult == ObserverResult::Event) {
      if (!isa<sim::EventType>((*result).getType())) {
        function.emitError("named-event observer did not produce an event");
        return failure();
      }
      result = sim::SimEventTriggeredOp::create(builder, function.getLoc(),
                                                builder.getI1Type(), *result)
                   .getResult();
    } else if (*parsedResult == ObserverResult::Differs) {
      Value displayed = values.lookup(displayedValuePath);
      if (displayed &&
          getDisplayedValueType((*result).getType()) != (*result).getType()) {
        Value first =
            arith::ConstantIntOp::create(builder, function.getLoc(), 0, 64);
        displayed = sim::SimContainerReadOp::create(
            builder, function.getLoc(), (*result).getType(), displayed, first);
      }
      if (!displayed || displayed.getType() != (*result).getType()) {
        function.emitError("observer has no displayed value to compare with");
        return failure();
      }
      llvm::SaveAndRestore change(comparesForChange, true);
      FailureOr<Value> equal =
          conditionalEqual(*result, displayed, (*result).getType(),
                           function.getLoc(), /*caseEquality=*/true);
      if (failed(equal))
        return failure();
      Value differs = arith::ConstantOp::create(builder, function.getLoc(),
                                                builder.getI1Type(),
                                                builder.getBoolAttr(true));
      result =
          arith::XOrIOp::create(builder, function.getLoc(), *equal, differs)
              .getResult();
    } else if (*parsedResult == ObserverResult::Flips) {
      Location location = function.getLoc();
      Value latest = values.lookup(latestValuePath);
      Value flipped = values.lookup(flippedBitPath);
      auto latestType =
          latest ? dyn_cast<sim::RefType>(latest.getType()) : sim::RefType{};
      if (!latestType || !flipped ||
          latestType.getElementType() != (*result).getType()) {
        function.emitError("observer has no latest value to compare with");
        return failure();
      }
      Value previous = sim::SimRefLoadOp::create(builder, location,
                                                 (*result).getType(), latest);
      FailureOr<Value> equal =
          conditionalEqual(*result, previous, (*result).getType(), location,
                           /*caseEquality=*/true);
      if (failed(equal))
        return failure();
      Value bit = sim::SimRefLoadOp::create(builder, location,
                                            builder.getI1Type(), flipped);
      Value unchanged = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(true));
      Value changed =
          arith::XOrIOp::create(builder, location, *equal, unchanged);
      Value next = arith::XOrIOp::create(builder, location, bit, changed);
      sim::SimRefStoreOp::create(builder, location, *result, latest);
      sim::SimRefStoreOp::create(builder, location, next, flipped);
      result = next;
    } else if (*parsedResult == ObserverResult::Truth) {
      if (roots.front()->hasAttr("talos.timing_path_condition_truth")) {
        FailureOr<Value> scalar = toPackedScalar(*result, function.getLoc());
        if (failed(scalar))
          return failure();
        if (auto logic = dyn_cast<sim::LogicType>((*scalar).getType())) {
          Type bitType = sim::LogicType::get(function.getContext(), 1);
          Value bit =
              logic.getWidth() == 1
                  ? *scalar
                  : Value(sim::SimLogicExtractOp::create(
                        builder, function.getLoc(), bitType, *scalar, 0));
          Value zero = sim::SimLogicConstantOp::create(
              builder, function.getLoc(), bitType,
              builder.getIntegerAttr(builder.getI1Type(), 0),
              builder.getIntegerAttr(builder.getI1Type(), 0));
          Value isZero = sim::SimLogicCompareOp::create(
              builder, function.getLoc(), builder.getI1Type(),
              sim::CompareKind::CaseEq, bit, zero);
          // IEEE 1800-2017 30.4.4.1 represents a multi-bit module-path
          // condition by its LSB and treats X/Z as true. Therefore only a
          // known zero disables the path; generic SV conditional truth is
          // intentionally not used here.
          result = arith::XOrIOp::create(
                       builder, function.getLoc(), isZero,
                       arith::ConstantOp::create(builder, function.getLoc(),
                                                 builder.getI1Type(),
                                                 builder.getBoolAttr(true)))
                       .getResult();
        } else if (auto integer = dyn_cast<IntegerType>((*scalar).getType())) {
          result = integer.getWidth() == 1 ? *scalar
                                           : Value(arith::TruncIOp::create(
                                                 builder, function.getLoc(),
                                                 builder.getI1Type(), *scalar));
        } else {
          return function.emitError(
              "timing path condition is not a packed integral value");
        }
      } else {
        result = truthValue(*result, function.getLoc());
        if (failed(result))
          return failure();
      }
    } else if (auto coerced = sim::get<sim::metadata::ObserverCoercedType>(
                   roots.front())) {
      if (isa<sim::ClassHandleType>((*result).getType()) &&
          coerced.getValue() == builder.getI64Type())
        result = sim::SimClassIdOp::create(builder, function.getLoc(),
                                           builder.getI64Type(), *result)
                     .getResult();
      else if (getComparedBitsType((*result).getType()) == coerced.getValue())
        result =
            lowerComparedBits(*result, coerced.getValue(), function.getLoc());
      else
        result = convert(*result, coerced.getValue(),
                         isSignedNode(roots.front()), function.getLoc());
      if (failed(result))
        return failure();
    } else if (!isa<FloatType>((*result).getType())) {
      result = toPackedScalar(*result, function.getLoc());
      if (failed(result))
        return failure();
    }
    if (function.getFunctionType().getNumResults() != 1 ||
        function.getFunctionType().getResult(0) != (*result).getType()) {
      function.emitError("observer result does not match its signature");
      return failure();
    }
    sim::SimReturnOp::create(builder, function.getLoc(), ValueRange{*result});
    return success();
  }
  struct TimingPathRuleState {
    struct Source {
      Value input;
      Value snapshot;
      std::string snapshotPath;
      uint64_t low = 0;
      uint64_t width = 0;
      uint64_t lsb = 0;
    };
    SmallVector<Source, 2> sources;
    std::array<int64_t, 12> delays;
    std::array<int64_t, 12> pulseReject;
    std::array<int64_t, 12> pulseError;
    std::array<int64_t, 3> legacyDelays;
    unsigned delayCount = 0;
    bool edgeSensitive = false;
    int32_t edgeIdentifier = 0;
    int32_t edgePolarity = 0;
    Value edgePending;
    Value edgeEpoch;
    int32_t conditionKind = 0;
    int32_t conditionGroup = 0;
    FlatSymbolRefAttr conditionEvaluator;
    SmallVector<Value, 4> conditionCaptures;
    uint64_t outputLow = 0;
    uint64_t outputWidth = 0;
    uint64_t outputRootWidth = 0;
    std::optional<uint64_t> driverNodeID;
    bool proceduralStorage = false;
    bool proceduralMonitor = false;
    int32_t proceduralWakeKind = 0;
    uint64_t siteID = 0;
    bool full = false;
    bool masked = false;
    bool pulseOnDetect = false;
    bool pulseShowCancelled = false;
  };
  SmallVector<TimingPathRuleState, 4> allTimingPathRules;
  auto readTimingPathInput = [&](Value input) -> Value {
    recordSensitivity(input);
    Value current;
    if (auto ref = dyn_cast<sim::RefType>(input.getType()))
      current = sim::SimRefLoadOp::create(builder, function.getLoc(),
                                          ref.getElementType(), input);
    else if (auto net = dyn_cast<sim::NetType>(input.getType()))
      current = sim::SimNetReadOp::create(builder, function.getLoc(),
                                          net.getElementType(), input);
    if (!current)
      return {};
    if (isa<IntegerType, sim::LogicType>(current.getType()))
      return current;
    FailureOr<Value> scalar = toPackedScalar(current, function.getLoc());
    return succeeded(scalar) ? *scalar : Value{};
  };
  if (auto rules = sim::get<sim::metadata::TimingPathRules>(function)) {
    bool proceduralActor = entryKind == sim::EntryKind::Always ||
                           entryKind == sim::EntryKind::AlwaysComb ||
                           entryKind == sim::EntryKind::AlwaysFF ||
                           entryKind == sim::EntryKind::AlwaysLatch;
    if ((entryKind != sim::EntryKind::Continuous &&
         entryKind != sim::EntryKind::PortOutput && !proceduralActor) ||
        rules.empty())
      return function.emitError("invalid timing path actor");
    for (auto rule : rules.getAsRange<sim::TimingPathRuleAttr>()) {
      DenseI64ArrayAttr delays = rule.getDelays();
      DenseI64ArrayAttr pulseReject = rule.getPulseReject();
      DenseI64ArrayAttr pulseError = rule.getPulseError();
      sim::TimingPathSelectionAttr selection = rule.getSelection();
      sim::TimingPathEdgeAttr edge = rule.getEdge();
      TimingPathRuleState state;
      if (sim::TimingPathProceduralAttr procedural = rule.getProcedural()) {
        state.proceduralStorage = true;
        state.proceduralWakeKind =
            static_cast<int32_t>(procedural.getWakeKind());
        state.proceduralMonitor = procedural.getMonitor();
        state.siteID = procedural.getSite();
      }
      if (state.proceduralStorage != proceduralActor)
        return function.emitError("timing path actor kind does not match rule");
      state.edgeSensitive = static_cast<bool>(edge);
      state.pulseOnDetect = rule.getPulseOnDetect();
      state.pulseShowCancelled = rule.getPulseShowCancelled();
      state.edgeIdentifier =
          edge ? static_cast<int32_t>(edge.getIdentifier()) : 0;
      state.edgePolarity = edge ? static_cast<int32_t>(edge.getPolarity()) : 0;
      state.masked = static_cast<bool>(selection);
      if (selection) {
        state.outputLow = selection.getOutputLow();
        state.outputWidth = selection.getOutputWidth();
        state.outputRootWidth = selection.getOutputRootWidth();
        state.full = selection.getFull();
        if (std::optional<uint64_t> driverNode = selection.getDriverNode())
          state.driverNodeID = *driverNode;
      }
      for (auto [index, terminal] : llvm::enumerate(
               llvm::zip(rule.getInputs().getAsRange<StringAttr>(),
                         rule.getSnapshots().getAsRange<StringAttr>()))) {
        auto [inputPath, snapshotPath] = terminal;
        Value input = values.lookup(inputPath.getValue());
        Value snapshot = values.lookup(snapshotPath.getValue());
        Value current = input ? readTimingPathInput(input) : Value{};
        if (!current || !snapshot || !isa<sim::RefType>(snapshot.getType()) ||
            cast<sim::RefType>(snapshot.getType()).getElementType() !=
                current.getType() ||
            !isa<IntegerType, sim::LogicType>(current.getType()))
          return function.emitError("invalid frozen timing path source");
        uint64_t low = 0;
        uint64_t width = sim::getPackedWidth(current.getType()).value_or(0);
        uint64_t lsb = 0;
        if (selection) {
          low = static_cast<uint64_t>(selection.getInputLows()[index]);
          width = static_cast<uint64_t>(selection.getInputWidths()[index]);
          std::optional<unsigned> rootWidth =
              sim::getPackedWidth(current.getType());
          if (!rootWidth || low >= *rootWidth || width > *rootWidth - low)
            return function.emitError("timing path source is out of bounds");
          if (edge) {
            lsb = static_cast<uint64_t>(selection.getInputLsbs()[index]);
            if (lsb < low || lsb >= low + width)
              return function.emitError(
                  "timing path source LSB is out of bounds");
          }
        }
        state.sources.push_back(
            {input, snapshot, snapshotPath.getValue().str(), low, width, lsb});
      }
      if (edge) {
        state.edgePending = values.lookup(edge.getPending().getValue());
        state.edgeEpoch = values.lookup(edge.getEpoch().getValue());
        sim::RefType pendingRef =
            state.edgePending
                ? dyn_cast<sim::RefType>(state.edgePending.getType())
                : sim::RefType{};
        sim::RefType epochRef =
            state.edgeEpoch
                ? dyn_cast<sim::RefType>(state.edgeEpoch.getType())
                : sim::RefType{};
        if (!pendingRef ||
            pendingRef.getElementType() !=
                builder.getIntegerType(state.outputRootWidth) ||
            !epochRef || epochRef.getElementType() != builder.getI64Type())
          return function.emitError(
              "invalid edge-sensitive timing path qualification state");
      }
      if (state.masked && !state.full && !state.edgeSensitive &&
          (state.sources.size() != 1 ||
           state.sources.front().width != state.outputWidth))
        return function.emitError("parallel timing path widths do not match");
      ArrayRef<int64_t> delayValues = delays.asArrayRef();
      state.delayCount = delayValues.size();
      int64_t rise = delayValues[0];
      int64_t fall = delayValues.size() == 1 ? rise : delayValues[1];
      int64_t turnoff = delayValues.size() == 1   ? rise
                        : delayValues.size() == 2 ? std::min(rise, fall)
                                                  : delayValues[2];
      state.legacyDelays = {rise, fall, turnoff};
      auto expand = [](ArrayRef<int64_t> values) {
        return timing::expandPathDelays(values.data(), values.size());
      };
      state.delays = expand(delayValues);
      state.pulseReject =
          expand(pulseReject ? pulseReject.asArrayRef() : delayValues);
      state.pulseError =
          expand(pulseError ? pulseError.asArrayRef() : delayValues);
      if (sim::TimingPathConditionAttr condition = rule.getCondition()) {
        state.conditionKind = static_cast<int32_t>(condition.getKind());
        state.conditionGroup = static_cast<int32_t>(condition.getGroup());
      }
      if (state.conditionKind ==
          static_cast<int32_t>(sim::TimingPathConditionKind::If)) {
        state.conditionEvaluator = rule.getCondition().getEvaluator();
        ArrayAttr captures = rule.getCondition().getCaptures();
        if (!state.conditionEvaluator || !captures)
          return function.emitError(
              "conditional timing path has no evaluator ABI");
        for (auto capturePath : captures.getAsRange<StringAttr>()) {
          Value capture = values.lookup(capturePath.getValue());
          if (!capture)
            capture = lvalues.lookup(capturePath.getValue());
          if (!capture)
            return function.emitError(
                "conditional timing path capture no longer resolves");
          state.conditionCaptures.push_back(capture);
        }
      }
      allTimingPathRules.push_back(std::move(state));
    }
  }

  // Keep track of the outer timing control. An always procedure returns to
  // this same control after every iteration, unlike a nested control that has
  // not necessarily been reached when an earlier statement updates a signal.
  if (entryKind == sim::EntryKind::AlwaysFF && roots.size() == 1 &&
      sim::has<sim::metadata::CheckerProcedure>(function))
    if (auto timed = dyn_cast<semantic::SVTimedStatementOp>(roots.front()))
      if (SmallVector<Operation *> children = getChildren(timed);
          children.size() == 2) {
        checkerSampledControl = children.front();
        checkerSampledStatement = children.back();
      }
  // IEEE 1800-2023 9.2.2.4: an ordinary always_ff repeats its outer event
  // control just like always. Preserve that proof for UPF gating (1801-2018
  // 9.6.7/9.7.3), including clock/reset event lists. Checker procedures use
  // their separate sampled-control path above. The marker also changes a wait's
  // self-wake flag, so a design without UPF keeps its original always_ff wait.
  if ((entryKind == sim::EntryKind::Always ||
       (entryKind == sim::EntryKind::AlwaysFF && loweringInputs.powerIntent &&
        !sim::has<sim::metadata::CheckerProcedure>(function))) &&
      roots.size() == 1) {
    Operation *outer = roots.front();
    // IEEE 1800-2023 9.3.5 permits a statement label before the event
    // control. For UPF it has the same edge-activation proof as a label on
    // the controlled body. Peel only a sole named sequential wrapper; work
    // preceding the wait, declarations and conditional waits are not proof.
    if (loweringInputs.powerIntent)
      if (auto block = dyn_cast<semantic::SVBlockStatementOp>(outer))
        if (block.getBlockSymbolAttr() && block.getBlockPathAttr() &&
            block.getBlockKind() == semantic::SVStatementBlockKind::Sequential) {
          auto children = getChildren(block);
          if (children.size() == 1)
            outer = children.front();
        }
    if (auto timed = dyn_cast<semantic::SVTimedStatementOp>(outer)) {
      SmallVector<Operation *> children = getChildren(timed);
      if (children.size() == 2) {
        topLevelAlwaysControl = children.front();
        if (isa<semantic::SVImplicitEventControlOp>(children.front()))
          topLevelWildcardControl = children.front();
      }
    }
  }

  Block *loopHeader = nullptr;
  Value previousUdpInputs, previousUdpState;
  if (loopsForever) {
    loopHeader = addBlock();
    auto udp = sim::get<sim::metadata::UdpMetadata>(function);
    if (udp && udp.getSequential()) {
      ArrayAttr ports = udp.getPorts();
      if (ports.size() < 2)
        return function.emitError(
            "sequential UDP has malformed frozen port metadata");
      unsigned inputCount = ports.size() - 1;
      auto previousType =
          sim::LogicType::get(function.getContext(), inputCount);
      auto planeType = IntegerType::get(function.getContext(), inputCount);
      bool twoState =
          native::has<native::TwoState>(function->getParentOfType<ModuleOp>());
      Value initialPrevious = sim::SimLogicConstantOp::create(
          builder, function.getLoc(), previousType,
          builder.getIntegerAttr(planeType, APInt::getZero(inputCount)),
          builder.getIntegerAttr(planeType,
                                 twoState ? APInt::getZero(inputCount)
                                          : APInt::getAllOnes(inputCount)));
      previousUdpInputs =
          loopHeader->addArgument(previousType, function.getLoc());
      SmallVector<Value> initialValues{initialPrevious};
      // The driver of a delayed output does not show the state: it still holds
      // the old value while an update is pending. Keep the state here.
      auto delays = sim::get<sim::metadata::PropagationDelays>(function);
      if ((delays && llvm::any_of(delays.asArrayRef(),
                                  [](int64_t delay) { return delay != 0; })) ||
          sim::has<sim::metadata::RuntimePropagationUnitDelay>(function) ||
          llvm::any_of(function.getArguments(), [&](BlockArgument argument) {
            return isa<sim::DriverType>(argument.getType()) &&
                   drivesDelayedNet(argument);
          })) {
        ParsedConstant initial{APInt(1, 0), APInt(1, twoState ? 0 : 1)};
        if (StringAttr spelling = udp.getInitValue()) {
          FailureOr<ParsedConstant> parsed =
              parseSVInteger(spelling.getValue(), 1, function.getLoc());
          if (failed(parsed))
            return failure();
          initial = *parsed;
        }
        auto stateType = sim::LogicType::get(function.getContext(), 1);
        initialValues.push_back(sim::SimLogicConstantOp::create(
            builder, function.getLoc(), stateType,
            builder.getIntegerAttr(builder.getI1Type(), initial.value),
            builder.getIntegerAttr(builder.getI1Type(), initial.unknown)));
        previousUdpState =
            loopHeader->addArgument(stateType, function.getLoc());
      }
      cf::BranchOp::create(builder, function.getLoc(), loopHeader,
                           initialValues);
    } else {
      emitBranch(loopHeader);
    }
    setCurrent(loopHeader);
    if (functionCoveragePoint) {
      Value context = function.getBody().front().getArgument(0);
      Value enabled = arith::ConstantOp::create(builder, function.getLoc(),
                                                builder.getI1Type(),
                                                builder.getBoolAttr(true));
      sim::SimCoveragePointHitOp::create(builder, function.getLoc(), context,
                                         enabled, functionCoveragePoint);
    }
  }
  auto buildTimingPathPlan =
      [&](MutableArrayRef<TimingPathRuleState> timingPathRules,
          std::optional<uint64_t> driverNodeID) -> LogicalResult {
    SmallVector<Value, 4> changed;
    SmallVector<Value, 4> changedMasks;
    struct SourceTransition {
      Value current;
      Value previous;
      Value differs;
      Value differenceMask;
    };
    llvm::StringMap<SourceTransition> changedSnapshots;
    llvm::StringMap<BitTransition> edgeTransitions;
    bool maskedRules = timingPathRules.front().masked;
    if (llvm::any_of(timingPathRules, [&](const TimingPathRuleState &rule) {
          return rule.masked != maskedRules ||
                 (maskedRules && rule.outputRootWidth !=
                                     timingPathRules.front().outputRootWidth);
        }))
      return function.emitError("incompatible timing path rule forms");
    IntegerType destinationMaskType =
        maskedRules
            ? builder.getIntegerType(timingPathRules.front().outputRootWidth)
            : IntegerType{};
    auto integerZero = [&](IntegerType type) {
      return arith::ConstantOp::create(builder, function.getLoc(), type,
                                       builder.getIntegerAttr(type, 0));
    };
    auto selectBits = [&](Value mask, uint64_t low, uint64_t width) -> Value {
      auto rootType = cast<IntegerType>(mask.getType());
      Value selected = mask;
      if (low != 0) {
        Value amount =
            arith::ConstantOp::create(builder, function.getLoc(), rootType,
                                      builder.getIntegerAttr(rootType, low));
        selected = arith::ShRUIOp::create(builder, function.getLoc(), selected,
                                          amount);
      }
      if (width != rootType.getWidth())
        selected =
            arith::TruncIOp::create(builder, function.getLoc(),
                                    builder.getIntegerType(width), selected);
      return selected;
    };
    auto placeBits = [&](Value selected, uint64_t low) -> Value {
      Value placed = selected;
      if (cast<IntegerType>(placed.getType()).getWidth() !=
          destinationMaskType.getWidth())
        placed = arith::ExtUIOp::create(builder, function.getLoc(),
                                        destinationMaskType, placed);
      if (low != 0) {
        Value amount = arith::ConstantOp::create(
            builder, function.getLoc(), destinationMaskType,
            builder.getIntegerAttr(destinationMaskType, low));
        placed =
            arith::ShLIOp::create(builder, function.getLoc(), placed, amount);
      }
      return placed;
    };
    SmallVector<Value, 4> applicable;
    SmallVector<Value, 4> applicableMasks;
    Value schedulerNow;
    for (TimingPathRuleState &rule : timingPathRules) {
      Value ruleChanged = arith::ConstantOp::create(
          builder, function.getLoc(), builder.getI1Type(),
          builder.getBoolAttr(false));
      Value ruleMask = maskedRules ? integerZero(destinationMaskType) : Value{};
      for (const TimingPathRuleState::Source &source : rule.sources) {
        auto cached = changedSnapshots.find(source.snapshotPath);
        if (cached == changedSnapshots.end()) {
          Value current = readTimingPathInput(source.input);
          Value previous = sim::SimRefLoadOp::create(
              builder, function.getLoc(), current.getType(), source.snapshot);
          std::optional<unsigned> sourceRootWidth =
              sim::getPackedWidth(current.getType());
          if (!sourceRootWidth)
            return function.emitError("timing path source has no packed width");
          IntegerType sourceMaskType = builder.getIntegerType(*sourceRootWidth);
          Value differs;
          Value differenceMask;
          if (isa<sim::LogicType>(current.getType()) && maskedRules) {
            differenceMask = sim::SimLogicCaseDifferenceMaskOp::create(
                builder, function.getLoc(), sourceMaskType, current, previous);
            Value zeroSource = integerZero(sourceMaskType);
            differs = arith::CmpIOp::create(builder, function.getLoc(),
                                            arith::CmpIPredicate::ne,
                                            differenceMask, zeroSource);
          } else if (isa<sim::LogicType>(current.getType())) {
            differs = sim::SimLogicCompareOp::create(
                builder, function.getLoc(), builder.getI1Type(),
                sim::CompareKind::CaseNe, current, previous);
          } else {
            if (maskedRules)
              differenceMask = arith::XOrIOp::create(builder, function.getLoc(),
                                                     current, previous);
            differs = arith::CmpIOp::create(builder, function.getLoc(),
                                            arith::CmpIPredicate::ne, current,
                                            previous);
          }
          sim::SimRefStoreOp::create(builder, function.getLoc(), current,
                                     source.snapshot);
          auto inserted = changedSnapshots.try_emplace(
              source.snapshotPath,
              SourceTransition{current, previous, differs, differenceMask});
          cached = inserted.first;
        }
        SourceTransition &transition = cached->second;
        Value terminalChanged = transition.differs;
        if (maskedRules) {
          Value selected;
          if (rule.proceduralStorage && rule.proceduralWakeKind != 2) {
            bool qualified = rule.proceduralWakeKind == 1;
            terminalChanged = arith::ConstantOp::create(
                builder, function.getLoc(), builder.getI1Type(),
                builder.getBoolAttr(qualified));
            selected = arith::ConstantOp::create(
                builder, function.getLoc(), builder.getI1Type(),
                builder.getBoolAttr(qualified));
          } else if (rule.edgeSensitive && rule.edgeIdentifier != 0) {
            std::string edgeKey =
                (source.snapshotPath + ":" + Twine(source.lsb)).str();
            auto edge = edgeTransitions.find(edgeKey);
            if (edge == edgeTransitions.end()) {
              edge = edgeTransitions
                         .try_emplace(edgeKey,
                                      classifyBitTransition(
                                          builder, function.getLoc(),
                                          transition.previous,
                                          transition.current, source.lsb))
                         .first;
            }
            selected = edge->second.posedge;
            if (rule.edgeIdentifier == 2)
              selected = edge->second.negedge;
            else if (rule.edgeIdentifier == 3)
              selected = arith::OrIOp::create(builder, function.getLoc(),
                                              edge->second.posedge,
                                              edge->second.negedge);
          } else {
            selected = selectBits(transition.differenceMask, source.low,
                                  source.width);
          }
          Value zeroSelected =
              integerZero(cast<IntegerType>(selected.getType()));
          terminalChanged = arith::CmpIOp::create(builder, function.getLoc(),
                                                  arith::CmpIPredicate::ne,
                                                  selected, zeroSelected);
          if (rule.full || rule.edgeSensitive) {
            APInt bits = APInt::getBitsSet(rule.outputRootWidth, rule.outputLow,
                                           rule.outputLow + rule.outputWidth);
            Value destination = arith::ConstantOp::create(
                builder, function.getLoc(), destinationMaskType,
                builder.getIntegerAttr(destinationMaskType, bits));
            Value zeroDest = integerZero(destinationMaskType);
            selected = arith::SelectOp::create(builder, function.getLoc(),
                                               terminalChanged, destination,
                                               zeroDest);
          } else {
            selected = placeBits(selected, rule.outputLow);
          }
          ruleMask =
              arith::OrIOp::create(builder, function.getLoc(), ruleMask,
                                   selected);
        }
        ruleChanged = arith::OrIOp::create(builder, function.getLoc(),
                                           ruleChanged, terminalChanged);
      }
      changed.push_back(ruleChanged);
      if (maskedRules)
        changedMasks.push_back(ruleMask);
    }

    SmallVector<Value, 4> conditions;
    llvm::DenseMap<int32_t, Value> anyConditional;
    Value knownTrue = arith::ConstantOp::create(builder, function.getLoc(),
                                                builder.getI1Type(),
                                                builder.getBoolAttr(true));
    for (TimingPathRuleState &rule : timingPathRules) {
      Value condition = knownTrue;
      if (rule.conditionKind == 1) {
        SmallVector<Value, 5> operands{
            function.getBody().front().getArgument(0)};
        llvm::append_range(operands, rule.conditionCaptures);
        condition = sim::SimCallOp::create(builder, function.getLoc(),
                                           TypeRange{builder.getI1Type()},
                                           rule.conditionEvaluator, operands,
                                           ArrayAttr{}, ArrayAttr{})
                        .getResult(0);
        Value previous = anyConditional.lookup(rule.conditionGroup);
        anyConditional[rule.conditionGroup] =
            previous ? arith::OrIOp::create(builder, function.getLoc(),
                                            previous, condition)
                     : condition;
      }
      conditions.push_back(condition);
    }

    if (maskedRules &&
        llvm::any_of(timingPathRules, [](const TimingPathRuleState &rule) {
          return rule.edgeSensitive || rule.proceduralStorage;
        }))
      schedulerNow = sim::SimTimeNowOp::create(
          builder, function.getLoc(), builder.getI64Type(),
          function.getBody().front().getArgument(0));
    for (auto [index, rule] : llvm::enumerate(timingPathRules)) {
      Value condition = conditions[index];
      if (rule.conditionKind == 2) {
        Value any = anyConditional.lookup(rule.conditionGroup);
        condition = any ? arith::XOrIOp::create(builder, function.getLoc(), any,
                                                knownTrue)
                        : knownTrue;
      }
      Value applicableMask;
      if (maskedRules) {
        Value zeroDest = integerZero(destinationMaskType);
        applicableMask = arith::SelectOp::create(
            builder, function.getLoc(), condition, changedMasks[index],
            zeroDest);
        if (rule.edgeSensitive) {
          Value pending = sim::SimRefLoadOp::create(builder, function.getLoc(),
                                                    destinationMaskType,
                                                    rule.edgePending);
          Value epoch = sim::SimRefLoadOp::create(builder, function.getLoc(),
                                                  builder.getI64Type(),
                                                  rule.edgeEpoch);
          Value sameEpoch = arith::CmpIOp::create(builder, function.getLoc(),
                                                  arith::CmpIPredicate::eq,
                                                  epoch, schedulerNow);
          Value zeroPending = integerZero(destinationMaskType);
          pending = arith::SelectOp::create(builder, function.getLoc(),
                                            sameEpoch, pending, zeroPending);
          applicableMask = arith::OrIOp::create(builder, function.getLoc(),
                                                pending, applicableMask);
          sim::SimRefStoreOp::create(builder, function.getLoc(), applicableMask,
                                     rule.edgePending);
          sim::SimRefStoreOp::create(builder, function.getLoc(), schedulerNow,
                                     rule.edgeEpoch);
        }
        applicableMasks.push_back(applicableMask);
      }
      if (maskedRules) {
        Value zeroDest = integerZero(destinationMaskType);
        applicable.push_back(arith::CmpIOp::create(builder, function.getLoc(),
                                                   arith::CmpIPredicate::ne,
                                                   applicableMask, zeroDest));
      } else {
        applicable.push_back(arith::AndIOp::create(builder, function.getLoc(),
                                                   changed[index], condition));
      }
    }
    if (maskedRules) {
      TimingPathMaskedPlan plan;
      plan.proceduralStorage = timingPathRules.front().proceduralStorage;
      plan.siteID = timingPathRules.front().siteID;
      if (plan.proceduralStorage)
        plan.qualificationTime = schedulerNow;
      if (llvm::any_of(timingPathRules, [&](const TimingPathRuleState &rule) {
            return rule.proceduralStorage != plan.proceduralStorage ||
                   rule.siteID != plan.siteID;
          }))
        return function.emitError("mixed procedural timing path sites");
      plan.transitionIndependent =
          llvm::all_of(timingPathRules,
                       [](const TimingPathRuleState &rule) {
                         return llvm::all_equal(rule.delays) &&
                                llvm::all_equal(rule.pulseReject) &&
                                llvm::all_equal(rule.pulseError);
                       }) &&
          llvm::all_of(timingPathRules, [&](const TimingPathRuleState &rule) {
            const TimingPathRuleState &first = timingPathRules.front();
            return rule.delays.front() == first.delays.front() &&
                   rule.pulseReject.front() == first.pulseReject.front() &&
                   rule.pulseError.front() == first.pulseError.front() &&
                   rule.pulseOnDetect == first.pulseOnDetect &&
                   rule.pulseShowCancelled == first.pulseShowCancelled;
          });
      plan.coverageMask = integerZero(destinationMaskType);
      for (auto [rule, mask] : llvm::zip(timingPathRules, applicableMasks)) {
        plan.coverageMask = arith::OrIOp::create(builder, function.getLoc(),
                                                 plan.coverageMask, mask);
        if (rule.edgeSensitive && rule.edgePending)
          plan.edgePending.push_back(rule.edgePending);
      }
      using PulsePolicy = std::tuple<int64_t, int64_t, int64_t, bool, bool>;
      // IEEE 1800-2017 30.7 associates reject/error limits with the delay
      // forming the trailing edge, and 30.7.4 makes on-detect/showcancelled
      // part of that output event policy. Coalesce only identical complete
      // policies; grouping merely by propagation delay would lose semantics.
      SmallVector<PulsePolicy, 12> distinctPolicies;
      unsigned policyTransitionCount = plan.transitionIndependent ? 1 : 12;
      for (const TimingPathRuleState &rule : timingPathRules)
        for (unsigned transition = 0; transition != policyTransitionCount;
             ++transition)
          distinctPolicies.emplace_back(
              rule.delays[transition], rule.pulseReject[transition],
              rule.pulseError[transition], rule.pulseOnDetect,
              rule.pulseShowCancelled);
      llvm::sort(distinctPolicies);
      distinctPolicies.erase(
          std::unique(distinctPolicies.begin(), distinctPolicies.end()),
          distinctPolicies.end());
      plan.groups.resize(distinctPolicies.size());
      for (auto [index, policy] : llvm::enumerate(distinctPolicies)) {
        plan.groups[index].masks.fill(integerZero(destinationMaskType));
        auto timeValue = [&](int64_t ticks) {
          Value value = arith::ConstantOp::create(
              builder, function.getLoc(), builder.getI64Type(),
              builder.getI64IntegerAttr(ticks));
          return Value(sim::SimTimeScaleOp::create(
              builder, function.getLoc(),
              sim::TimeType::get(function.getContext()), value,
              builder.getI64IntegerAttr(1), builder.getBoolAttr(false)));
        };
        plan.groups[index].delay = timeValue(std::get<0>(policy));
        plan.groups[index].delayTicks = std::get<0>(policy);
        plan.groups[index].pulseReject = std::get<1>(policy);
        plan.groups[index].pulseError = std::get<2>(policy);
        plan.groups[index].pulseOnDetect = std::get<3>(policy);
        plan.groups[index].pulseShowCancelled = std::get<4>(policy);
        plan.groups[index].pulseControlled =
            std::get<1>(policy) != std::get<0>(policy) ||
            std::get<2>(policy) != std::get<0>(policy) || std::get<3>(policy) ||
            std::get<4>(policy);
      }
      bool batchPulseControlled =
          llvm::any_of(plan.groups, [](const TimingPathDelayGroup &group) {
            return group.pulseControlled;
          });
      if (batchPulseControlled) {
        // IEEE 1800-2017 30.7 classifies a pulse across its leading and
        // trailing transitions, which can select different static groups.
        // Make the mode batch-wide so mixed styled/unstyled packed paths keep
        // one coherent pending calendar. Ordinary batches retain minimal IR.
        for (TimingPathDelayGroup &group : plan.groups)
          group.pulseControlled = true;
      }
      unsigned transitionCount = plan.transitionIndependent ? 1 : 12;
      for (unsigned transition = 0; transition != transitionCount;
           ++transition) {
        SmallVector<unsigned, 4> order;
        for (unsigned index = 0; index != timingPathRules.size(); ++index)
          order.push_back(index);
        llvm::sort(order, [&](unsigned lhs, unsigned rhs) {
          return timingPathRules[lhs].delays[transition] <
                 timingPathRules[rhs].delays[transition];
        });
        Value claimed = integerZero(destinationMaskType);
        for (unsigned index : order) {
          Value available = arith::AndIOp::create(
              builder, function.getLoc(), applicableMasks[index],
              arith::XOrIOp::create(
                  builder, function.getLoc(), claimed,
                  arith::ConstantOp::create(
                      builder, function.getLoc(), destinationMaskType,
                      builder.getIntegerAttr(
                          destinationMaskType,
                          APInt::getAllOnes(destinationMaskType.getWidth())))));
          PulsePolicy policy{timingPathRules[index].delays[transition],
                             timingPathRules[index].pulseReject[transition],
                             timingPathRules[index].pulseError[transition],
                             timingPathRules[index].pulseOnDetect,
                             timingPathRules[index].pulseShowCancelled};
          unsigned group = static_cast<unsigned>(
              llvm::lower_bound(distinctPolicies, policy) -
              distinctPolicies.begin());
          plan.groups[group].masks[transition] = arith::OrIOp::create(
              builder, function.getLoc(), plan.groups[group].masks[transition],
              available);
          claimed = arith::OrIOp::create(builder, function.getLoc(), claimed,
                                         applicableMasks[index]);
        }
      }
      if (plan.transitionIndependent)
        for (TimingPathDelayGroup &group : plan.groups)
          for (unsigned transition = 1; transition != group.masks.size();
               ++transition)
            group.masks[transition] = group.masks.front();
      if (driverNodeID)
        timingPathMaskedPlans.try_emplace(*driverNodeID, std::move(plan));
      else
        timingPathMaskedPlan = std::move(plan);
    } else {
      if (llvm::any_of(timingPathRules, [](const TimingPathRuleState &rule) {
            return rule.delayCount > 3;
          }))
        return function.emitError(
            "six/twelve timing paths require packed destination metadata");
      std::array<Value, 3> selected;
      for (unsigned transition = 0; transition != selected.size();
           ++transition) {
        SmallVector<unsigned, 4> order;
        for (unsigned index = 0; index != timingPathRules.size(); ++index)
          order.push_back(index);
        llvm::sort(order, [&](unsigned lhs, unsigned rhs) {
          return timingPathRules[lhs].legacyDelays[transition] >
                 timingPathRules[rhs].legacyDelays[transition];
        });
        Value selectedTicks = arith::ConstantOp::create(
            builder, function.getLoc(), builder.getI64Type(),
            builder.getI64IntegerAttr(0));
        for (unsigned index : order) {
          Value delayTicks = arith::ConstantOp::create(
              builder, function.getLoc(), builder.getI64Type(),
              builder.getI64IntegerAttr(
                  timingPathRules[index].legacyDelays[transition]));
          selectedTicks = arith::SelectOp::create(builder, function.getLoc(),
                                                  applicable[index], delayTicks,
                                                  selectedTicks);
        }
        selected[transition] = sim::SimTimeScaleOp::create(
            builder, function.getLoc(),
            sim::TimeType::get(function.getContext()), selectedTicks,
            builder.getI64IntegerAttr(1), builder.getBoolAttr(false));
      }
      if (driverNodeID)
        return function.emitError(
            "driver-specific timing paths require masked rules");
      timingPathDelays = selected;
    }
    return success();
  };
  auto materializeTimingPathPlans = [&]() -> LogicalResult {
    if (allTimingPathRules.empty())
      return success();
    // Every path plan schedules with the path's delays, so it would never
    // read the cells of delays VPI may write (IEEE 1800-2023 38.32); such a
    // primitive is never writable.
    if (sim::has<sim::metadata::VpiDelayCells>(function) ||
        sim::has<sim::metadata::VpiPrimitiveDelaySource>(function))
      return function.emitError(
          "VPI-writable primitive delays cannot follow path timing");
    bool keyed = allTimingPathRules.front().driverNodeID.has_value();
    if (llvm::any_of(allTimingPathRules, [&](const TimingPathRuleState &rule) {
          return rule.driverNodeID.has_value() != keyed;
        }))
      return function.emitError("mixed timing path driver identities");
    if (!keyed) {
      if (failed(buildTimingPathPlan(allTimingPathRules, std::nullopt)))
        return failure();
    } else {
      llvm::MapVector<uint64_t, SmallVector<TimingPathRuleState, 4>> groups;
      for (TimingPathRuleState &rule : allTimingPathRules)
        groups[*rule.driverNodeID].push_back(std::move(rule));
      for (auto &entry : groups)
        if (failed(buildTimingPathPlan(entry.second, entry.first)))
          return failure();
    }
    return success();
  };
  if (!allTimingPathRules.empty() &&
      allTimingPathRules.front().proceduralStorage &&
      (entryKind == sim::EntryKind::Always ||
       entryKind == sim::EntryKind::AlwaysFF) &&
      llvm::any_of(allTimingPathRules, [](const TimingPathRuleState &rule) {
        return rule.proceduralMonitor;
      })) {
    initializeProceduralTimingPaths = [&]() -> LogicalResult {
      llvm::StringSet<> initializedSnapshots;
      for (TimingPathRuleState &rule : allTimingPathRules) {
        if (!rule.proceduralMonitor)
          continue;
        for (const TimingPathRuleState::Source &source : rule.sources) {
          if (!initializedSnapshots.insert(source.snapshotPath).second)
            continue;
          Value current = readTimingPathInput(source.input);
          if (!current)
            return function.emitError(
                "procedural timing path source cannot be initialized");
          // IEEE 1800-2017 9.4.2 starts edge detection from the value present
          // when the event control is encountered. Seed the shared snapshot
          // before suspending so observer-side monitoring never invents an
          // X-to-known edge from design-storage initialization.
          sim::SimRefStoreOp::create(builder, function.getLoc(), current,
                                     source.snapshot);
        }
      }
      return success();
    };
  }
  if (!allTimingPathRules.empty() &&
      allTimingPathRules.front().proceduralStorage &&
      (entryKind == sim::EntryKind::Always ||
       entryKind == sim::EntryKind::AlwaysFF)) {
    prepareProceduralTimingPaths = materializeTimingPathPlans;
  } else if (failed(materializeTimingPathPlans())) {
    return failure();
  }
  auto primitive =
      ::talos::schedule::get<::talos::schedule::Field::PrimitiveName>(function);
  SmallVector<Operation *> driverRoots;
  if ((primitive || entryKind == sim::EntryKind::Continuous) &&
      sim::has<sim::metadata::RuntimePropagationUnitDelay>(function)) {
    for (Operation *root : roots) {
      if (isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(root)) {
        if (!runtimePropagationControl)
          runtimePropagationControl = root;
      } else {
        driverRoots.push_back(root);
      }
    }
    roots = driverRoots;
  }
  llvm::MapVector<Value, ReferenceWindows> implicitProcessWrites;
  auto *savedWrites = observedWrites;
  llvm::SetVector<Value> implicitProcessDependencies;
  llvm::SaveAndRestore implicitSet(implicitProcessDependencySet,
                                   &implicitProcessDependencies);
  llvm::SetVector<Value> *savedDependencies = observedDependencies;
  bool excludesWrittenSensitivity = entryKind == sim::EntryKind::AlwaysComb ||
                                    entryKind == sim::EntryKind::AlwaysLatch;
  bool hasImplicitSensitivity = excludesWrittenSensitivity ||
                                entryKind == sim::EntryKind::Continuous ||
                                entryKind == sim::EntryKind::PortInput ||
                                entryKind == sim::EntryKind::PortOutput;
  if (excludesWrittenSensitivity) {
    observedWrites = &implicitProcessWrites;
    observeNonblockingWrites = true;
  }
  if (hasImplicitSensitivity)
    observedDependencies = &implicitProcessDependencies;
  LogicalResult lowered = success();
  Value nextUdpInputs, nextUdpState;
  if (primitive) {
    lowered = lowerPrimitive(primitive.getValue(), roots, previousUdpInputs,
                             previousUdpInputs ? &nextUdpInputs : nullptr,
                             previousUdpState,
                             previousUdpState ? &nextUdpState : nullptr);
  } else if (blockEventTargetID) {
    SmallVector<Operation *> body(roots);
    if (body.size() == 1 && isa<semantic::SVStatementListOp>(body.front()))
      body = getChildren(body.front());

    // A subroutine activation initializes its leading block-item
    // declarations before executing its first statement. IEEE 1800-2017 and
    // IEEE 1800-2023 19.3 place a block-event `begin` sample immediately
    // before that first statement, so declaration initializers (including
    // calls with visible side effects) must complete before the sample.
    while (!body.empty() &&
           isa<semantic::SVVariableDeclStatementOp>(body.front())) {
      if (failed(lowerStatement(body.front()))) {
        lowered = failure();
        break;
      }
      body.erase(body.begin());
    }
    // The execution of a body without a statement starts and ends too.
    if (succeeded(lowered)) {
      emitCovergroupBlockEvent(blockEventTargetID.getValue().getZExtValue(),
                               /*eventKind=*/0,
                               body.empty()
                                   ? function.getLoc()
                                   : getSemanticLocation(body.front()));
      coverageBlockEventStarted = true;
      lowered = lowerSequence(body);
    }
  } else {
    lowered = lowerSequence(roots);
  }
  observedWrites = savedWrites;
  observedDependencies = savedDependencies;
  prepareProceduralTimingPaths = {};
  initializeProceduralTimingPaths = {};
  if (failed(lowered))
    return failure();
  if (usedTimingPathMaskedPlans.size() != timingPathMaskedPlans.size())
    return function.emitError(
        "timing path driver identity did not match an assignment leaf");
  auto warnOmission = [&](bool empty) {
    if (excludesWrittenSensitivity)
      snapshot.warnOmittedRead(function,
                               entryKind == sim::EntryKind::AlwaysComb
                                   ? "always_comb"
                                   : "always_latch",
                               empty);
  };
  if (!current->empty() && current->back().hasTrait<OpTrait::IsTerminator>()) {
    warnOmission(sensitivity.empty());
    return success();
  }

  // A trailing block created by `break`, `continue`, or `return` may be
  // unreachable; terminate it with defaults rather than an implicit loop.
  llvm::DenseSet<Block *> reachable;
  SmallVector<Block *> worklist{&function.getBody().front()};
  while (!worklist.empty()) {
    Block *block = worklist.pop_back_val();
    if (!reachable.insert(block).second || block->empty())
      continue;
    for (Block *successor : block->back().getSuccessors())
      worklist.push_back(successor);
  }
  if (!reachable.contains(current)) {
    warnOmission(sensitivity.empty());
    SmallVector<Value> defaults;
    for (Type type : function.getFunctionType().getResults()) {
      Value value = createDefaultValue(builder, function.getLoc(), type);
      if (!value) {
        function.emitError()
            << "cannot terminate unreachable block for result type " << type;
        return failure();
      }
      defaults.push_back(value);
    }
    sim::SimReturnOp::create(builder, function.getLoc(), defaults);
    return success();
  }

  if (!loopsForever) {
    if (entryKind == sim::EntryKind::Function ||
        entryKind == sim::EntryKind::Task)
      return emitFunctionReturn(function.getLoc(), std::nullopt);
    if (hasVPIFrameInstrumentation())
      emitVPIFrameLeaves(0, function.getLoc());
    sim::SimReturnOp::create(builder, function.getLoc(), ValueRange{});
    return success();
  }

  // An implicitly sensitive process waits on everything it read; an explicitly
  // timed `always` block re-enters its own timing control instead.
  if (entryKind != sim::EntryKind::AlwaysComb &&
      entryKind != sim::EntryKind::AlwaysLatch &&
      entryKind != sim::EntryKind::Continuous &&
      entryKind != sim::EntryKind::PortInput &&
      entryKind != sim::EntryKind::PortOutput) {
    // IEEE 1800-2017 9.2.2.1: an always procedure whose body has no timing
    // control cannot advance simulation time, which deadlocks the run. What
    // the rest of the time slot does is not settled by the standard: 4.7 says
    // a simulator *may* suspend a process that reached no time control and
    // interleave others, but does not require it, and 4.6 promises no
    // fairness. Interleaving would let the slot keep running, but every value
    // it then produced would depend on an ordering the standard leaves open,
    // so a run that looked like it worked would not be one to trust. Report
    // the deadlock instead and leave the loop as written.
    bool suspends = false;
    llvm::DenseSet<Block *> visited;
    SmallVector<Block *> pending{loopHeader};
    while (!pending.empty() && !suspends) {
      Block *block = pending.pop_back_val();
      if (!visited.insert(block).second || block->empty())
        continue;
      Operation &terminator = block->back();
      if (isa<sim::SimSuspendDelayOp, sim::SimSuspendChangeOp,
              sim::SimSuspendEdgeOp, sim::SimSuspendEdgeIffOp,
              sim::SimSuspendAnyOp, sim::SimSuspendEventOp,
              sim::SimSuspendEventOrderOp, sim::SimSuspendMailboxOp,
              sim::SimSuspendSemaphoreOp, sim::SimSuspendForeverOp,
              sim::SimSuspendAwaitOp, sim::SimSuspendJoinOp,
              sim::SimSuspendChildrenOp, sim::SimSuspendObserveOp,
              sim::SimTaskCallOp>(terminator)) {
        suspends = true;
        break;
      }
      for (Block *successor : terminator.getSuccessors())
        pending.push_back(successor);
    }
    if (!suspends)
      emitWarning(function.getLoc())
          << "always procedure has no timing control, so simulation time "
             "cannot advance once it starts and the run will not terminate";
    cf::BranchOp::create(builder, function.getLoc(), loopHeader);
    return success();
  }
  // IEEE 1800-2023 9.2.2.2.1 excludes any expression also written by an
  // always_comb (and, by 9.2.2.3, always_latch) from implicit sensitivity.
  // Expressions are compared by longest static prefix (11.5.3), and 9.2.2.2
  // lets another process assign an element whose prefix does not overlap:
  // reading `w[0]` while writing `w[1]` keeps watching `w[0]`. A written
  // declaration, packed or unpacked, keeps a view of each read window the block
  // does not write.
  for (Value read : virtualInterfaceReadSensitivity)
    sensitivity.insert(read);
  for (Value written : virtualInterfaceWrittenSensitivity)
    implicitProcessWrites[written].push_back({0, UINT64_MAX});
  // A write through a virtual interface handle writes the same part of the
  // member of whichever instance the handle selects (IEEE 1800-2023 25.9).
  // A write whose part is not known here writes all of it.
  for (auto &[selection, targets] : virtualInterfaceWrittenSelections) {
    ReferenceWindows windows;
    if (auto found = implicitProcessWrites.find(selection);
        found != implicitProcessWrites.end())
      windows = found->second;
    auto calleePart = calleePartWrites.find(selection);
    bool calleeWritesPart = calleePart != calleePartWrites.end();
    bool calleeNonblocking = calleeWritesPart && calleePart->second;
    if (windows.empty() && !calleeWritesPart)
      windows.push_back({0, UINT64_MAX});
    bool nonblocking = observedNonblockingWrites.contains(selection);
    for (Value target : targets) {
      if (!windows.empty())
        llvm::append_range(implicitProcessWrites[target], windows);
      if (nonblocking)
        observedNonblockingWrites.insert(target);
      if (calleeWritesPart)
        calleePartWrites[target] |= calleeNonblocking;
    }
  }
  shareInterfaceMemberWrites(implicitProcessWrites);
  // The published copies of sampled values do not exist yet. What the process
  // reads from them is subject to the same writes. The unknown part of a
  // variable that a function writes has the whole variable as its longest
  // static prefix (11.5.3).
  if (entryKind == sim::EntryKind::AlwaysComb ||
      entryKind == sim::EntryKind::AlwaysLatch) {
    SmallVector<int64_t> writes;
    auto add = [&](Value root, uint64_t offset, uint64_t width) {
      DictionaryAttr capture = getSignalCapture(root);
      auto descriptor = capture ? capture.getAs<IntegerAttr>(
                                      sim::metadata::DescriptorId::getNameStr())
                                : IntegerAttr{};
      if (!descriptor || !isa<sim::RefType>(root.getType()))
        return;
      writes.append({descriptor.getInt(), static_cast<int64_t>(offset),
                     width == UINT64_MAX ? -1 : static_cast<int64_t>(width)});
    };
    for (const auto &[root, windows] : implicitProcessWrites)
      for (auto [offset, width] : windows)
        add(root, offset, width);
    for (const auto &[root, nonblocking] : calleePartWrites)
      add(root, 0, UINT64_MAX);
    if (!writes.empty())
      sim::set<sim::metadata::ImplicitWrites>(
          function, builder.getDenseI64ArrayAttr(writes));
  }
  // Longest-static-prefix sensitivity also applies when this procedure does
  // not write the declaration. Watching the whole input in that case wakes
  // on unrelated fields and elements and can create false combinational
  // feedback through other processes (9.2.2.2.1, 11.5.3).
  //
  // A subroutine may write what it gets by ref (13.5.2), and which part it
  // writes is not known here. Such a variable stays watched, for what it only
  // reads, and the process's own stores must not wake it. So does a variable
  // that a called function writes in a part not known here.
  bool watchesOwnWrites =
      sim::has<sim::metadata::PassesWritableReference>(function);
  // The parts of a declaration of `span` bits that `windows` name.
  auto merged = [&](const ReferenceWindows &windows, uint64_t span) {
    SmallVector<std::pair<uint64_t, uint64_t>> spans;
    for (auto [offset, width] : windows)
      if (offset < span)
        spans.push_back(
            {offset, width < span - offset ? offset + width : span});
    llvm::sort(spans);
    SmallVector<std::pair<uint64_t, uint64_t>> result;
    for (auto part : spans)
      if (!result.empty() && part.first <= result.back().second)
        result.back().second = std::max(result.back().second, part.second);
      else
        result.push_back(part);
    return result;
  };
  SmallVector<Value> convertedReads;
  SmallVector<Value> originalSensitivity(sensitivity.getArrayRef());
  for (Value watched : originalSensitivity) {
    auto writes = implicitProcessWrites.find(watched);
    auto calleePart = calleePartWrites.find(watched);
    bool calleeWritesPart = calleePart != calleePartWrites.end();
    bool written = writes != implicitProcessWrites.end() || calleeWritesPart;
    // A hierarchical or virtual interface net can have read windows.
    // Other net reads already have views (recordNetViewSensitivity).
    auto reads = sensitivityReadWindows.find(watched);
    if (!written &&
        (reads == sensitivityReadWindows.end() ||
         llvm::is_contained(reads->second,
                            SensitivityRead{0, UINT64_MAX})))
      continue;
    Type stored;
    if (auto reference = dyn_cast<sim::RefType>(watched.getType()))
      stored = reference.getElementType();
    else if (auto net = dyn_cast<sim::NetType>(watched.getType());
             net && !written)
      stored = net.getElementType();
    std::optional<uint64_t> span =
        stored ? sim::getProvenanceSpan(stored) : std::nullopt;
    if (!span || reads == sensitivityReadWindows.end()) {
      if (written)
        sensitivity.remove(watched);
      continue;
    }
    // Merge the read and written windows within the declaration, then keep
    // the read bits no write covers. A process watches only the parts it
    // reads, so processes that each pass their own element by ref do not wake
    // each other when the subroutine writes it.
    ReferenceWindows raw, converted;
    for (auto [offset, width, toBits] : reads->second) {
      auto &parts = toBits && excludesWrittenSensitivity ? converted : raw;
      parts.push_back({offset, width});
    }
    auto readSpans = merged(raw, *span);
    // Use one subscription for hierarchical reads of a packed net. Gaps
    // between disjoint selects can cause extra activations.
    if (isa<sim::NetType>(watched.getType()) && sim::getPackedWidth(stored) &&
        !virtualInterfaceReadSensitivity.contains(watched) &&
        converted.empty() && readSpans.size() > 1) {
      readSpans.front().second = readSpans.back().second;
      readSpans.resize(1);
    }
    if (!written && readSpans.size() == 1 && readSpans.front().first == 0 &&
        readSpans.front().second == *span)
      continue;
    auto covered = writes != implicitProcessWrites.end()
                       ? merged(writes->second, *span)
                       : SmallVector<std::pair<uint64_t, uint64_t>>{};
    // A packed variable needs at most one view for each part it reads.
    bool nonblocking = observedNonblockingWrites.contains(watched) ||
                       (calleeWritesPart && calleePart->second);
    unsigned limit = sim::getPackedWidth(stored) || holdsContainer(stored)
                         ? UINT_MAX
                     : nonblocking ? maxNonblockingSensitivityViews
                                   : maxSensitivityViews;
    SmallVector<sim::StorageView> views;
    bool planned = true;
    auto forUnwritten = [&](uint64_t begin, uint64_t end, auto plan) {
      for (auto [writeBegin, writeEnd] : covered) {
        if (writeEnd <= begin || writeBegin >= end)
          continue;
        if (writeBegin > begin)
          plan(begin, writeBegin);
        begin = std::max(begin, writeEnd);
      }
      if (begin < end)
        plan(begin, end);
    };
    for (auto [begin, end] : readSpans)
      forUnwritten(begin, end, [&](uint64_t low, uint64_t high) {
        planned = planned &&
                  sim::planStorageViews(stored, low, high - low, limit, views);
      });
    // Compare each range after conversion (6.11.2, 7.3.1). A raw read
    // of another part of the same storage still needs both planes.
    SmallVector<sim::StorageView> bitViews;
    for (auto [begin, end] : merged(converted, *span))
      forUnwritten(begin, end, [&](uint64_t low, uint64_t high) {
        planned = planned && sim::planStorageViews(stored, low, high - low,
                                                   UINT_MAX, bitViews);
      });
    // A union without a member that names exactly the read bits is watched
    // whole, with what the process writes there.
    auto viewsOwnWrite = [&](const sim::StorageView &view) {
      uint64_t begin = view.low;
      Type type = stored;
      for (int64_t index : view.path) {
        begin += sim::getAggregateProvenanceSubelement(type, index)->first;
        type = sim::getAggregateElementType(type, index);
      }
      auto next = llvm::partition_point(
          covered, [&](auto span) { return span.second <= begin; });
      return next != covered.end() && next->first < begin + view.width;
    };
    bool ownWrites =
        written &&
        (!planned ||
         (calleeWritesPart && (!views.empty() || !bitViews.empty())) ||
         llvm::any_of(bitViews, viewsOwnWrite) ||
         llvm::any_of(views, viewsOwnWrite));
    // Its nonblocking updates arrive while the process already waits: watching
    // them wakes it on its own update, and not watching them misses the
    // changes other processes make to what it reads (9.2.2.2.1).
    if (ownWrites && nonblocking) {
      std::string name;
      for (const llvm::StringMap<Value> *paths : {&values, &lvalues})
        for (const auto &entry : *paths)
          if (entry.getValue() == watched &&
              (name.empty() || entry.getKey() < name))
            name = entry.getKey().str();
      name = name.empty() ? "a variable" : "'" + name + "'";
      if (calleeWritesPart && calleePart->second)
        return emitError(function.getLoc())
               << "a process with implicit sensitivity calls a function that "
                  "writes part of "
               << name
               << " with a nonblocking assignment; the part is not known "
                  "here, so the process cannot watch "
               << name << " without waking on that update";
      return emitError(function.getLoc())
             << "a process with implicit sensitivity writes part of " << name
             << " with a nonblocking assignment and cannot watch the rest of "
                "it separately";
    }
    watchesOwnWrites |= ownWrites;
    // An array too large to watch element by element stays watched whole.
    if (!planned)
      continue;
    sensitivity.remove(watched);
    for (const auto &view : bitViews)
      convertedReads.push_back(
          sim::createStorageView(builder, function.getLoc(), watched, view));
    for (const sim::StorageView &view : views)
      sensitivity.insert(sim::createStorageView(builder, function.getLoc(),
                                                watched, view));
  }

  // Rebuild watches of containers at the wait so that they dominate it.
  // A dynamic array replaced whole or changed with a method by the
  // block or one of its functions is written (9.2.2.2.1). A block that
  // stores only some elements keeps watching the others.
  auto writtenWhole = [&](sim::SimManagedWatchOp watch) {
    if (watch.getKind() != sim::ManagedWatchKind::ContainerSize)
      return false;
    // The window of the variable the array is loaded from, through constant
    // extracts of the loaded aggregate.
    Value value = getStoredElement(watch.getInput());
    SmallVector<int64_t> indices;
    while (auto extract = value.getDefiningOp<sim::SimAggregateExtractOp>()) {
      indices.push_back(extract.getIndex());
      value = getStoredElement(extract.getInput());
    }
    auto load = value.getDefiningOp<sim::SimRefLoadOp>();
    if (!load)
      return false;
    ReferenceWindow read = getReferenceWindow(load.getReference());
    Type type = load.getType();
    for (int64_t index : llvm::reverse(indices)) {
      auto child = sim::getAggregateProvenanceSubelement(type, index);
      if (read.width == UINT64_MAX || index < 0 || !child) {
        read = {read.root, 0, UINT64_MAX};
        break;
      }
      read.offset += child->first;
      type = sim::getAggregateElementType(type, index);
    }
    if (!indices.empty() && read.width != UINT64_MAX) {
      std::optional<uint64_t> width = sim::getElementStorageSpan(type);
      read.width = width ? *width : UINT64_MAX;
      if (!width)
        read.offset = 0;
    }
    auto writes = wholeContainerWrites.find(read.root);
    if (writes == wholeContainerWrites.end())
      return false;
    return llvm::any_of(writes->second, [&](auto window) {
      auto [offset, width] = window;
      if (width == UINT64_MAX)
        return true;
      return read.width != UINT64_MAX && read.offset >= offset &&
             read.offset - offset <= width &&
             read.width <= width - (read.offset - offset);
    });
  };
  // Two reads of one dynamic array each watch it: wait on it once.
  Block *waitBlock = current;
  Operation *waitStart = current->empty() ? nullptr : &current->back();
  bool waitsForReports = false;
  SharedSelections selections(*this);
  for (Value dependency : implicitProcessDependencies) {
    auto managed = dependency.getDefiningOp<sim::SimManagedWatchOp>();
    if (!managed || writtenWhole(managed))
      continue;
    // Direct event-state watches also see expiry for continuous assignments.
    // Only the trigger itself resumes a procedural reader (15.5.3).
    waitsForReports |= excludesWrittenSensitivity &&
                       managed.getKind() == sim::ManagedWatchKind::Event;
    FailureOr<Value> watch = rematerializeImplicitWatch(dependency);
    if (failed(watch)) {
      reportManagedWatchWhereMade(dependency, loopHeader, nullptr);
      waitsForReports = true;
      continue;
    }
    if (llvm::none_of(sensitivity, [&](Value watched) {
          return isa<sim::ManagedWatchType>(watched.getType()) &&
                 computesSameValue(watched, *watch, waitBlock, waitStart);
        }))
      sensitivity.insert(*watch);
  }
  // A net view selected inside a branch does not dominate the wait. Rebuild
  // its constant view chain from the capture at the wait point, and drop it
  // when the whole capture is already watched.
  {
    llvm::SetVector<Value> watched;
    for (Value value : sensitivity) {
      SmallVector<sim::SimNetExtractOp> chain;
      Value root = value;
      while (auto extract = root.getDefiningOp<sim::SimNetExtractOp>()) {
        chain.push_back(extract);
        root = extract.getInput();
      }
      if (chain.empty()) {
        watched.insert(value);
        continue;
      }
      if (sensitivity.contains(root))
        continue;
      if (!dominatesCurrent(value)) {
        Value rebuilt = root;
        for (sim::SimNetExtractOp extract : llvm::reverse(chain))
          rebuilt = sim::SimNetExtractOp::create(
              builder, extract.getLoc(), extract.getResult().getType(), rebuilt,
              extract.getLowBitAttr());
        value = rebuilt;
      }
      watched.insert(value);
    }
    sensitivity = std::move(watched);
  }
  for (auto [storage, type] : highZReads)
    sensitivity.insert(getContextStorage(storage, type));
  // IEEE 1800-2023 10.6.2: a release of the variable evaluates it again.
  for (Operation *root : roots)
    if (auto epochs = sim::get<sim::metadata::ReleaseEpochStorage>(root))
      for (int64_t epoch : epochs.asArrayRef())
        sensitivity.insert(getContextStorage(epoch, builder.getI64Type()));
  SmallVector<Value> observers, initials;
  auto observe = [&](Value reference, Location location,
                     const ContainerElement *element, bool toBits) {
    auto observed = observeArgument(reference, location, element, toBits);
    if (failed(observed))
      return failure();
    observers.push_back(observed->first);
    initials.push_back(observed->second);
    return success();
  };
  llvm::MapVector<std::pair<Value, uint64_t>, Value> arrays;
  auto getArray = [&](const ContainerElement &element) -> Value {
    Value &array = arrays[{element.reference, element.offset}];
    SmallVector<sim::StorageView> views;
    if (!array &&
        sim::planStorageViews(getReferenceElementType(element.reference),
                              element.offset, /*width=*/64, 1, views))
      array = sim::createStorageView(builder, function.getLoc(),
                                     element.reference, views.front());
    return array;
  };
  // A read of the whole array waits for any change in it.
  auto watchContents = [&](Value array) {
    Value loaded = sim::SimRefLoadOp::create(
        builder, function.getLoc(), getReferenceElementType(array), array);
    Value watch = sim::SimManagedWatchOp::create(
        builder, function.getLoc(),
        sim::ManagedWatchType::get(function.getContext()), loaded,
        sim::ManagedWatchKind::ContainerSize);
    if (llvm::none_of(sensitivity, [&](Value watched) {
          return isa<sim::ManagedWatchType>(watched.getType()) &&
                 computesSameValue(watched, watch, waitBlock, waitStart);
        }))
      sensitivity.insert(watch);
  };
  if (excludesWrittenSensitivity)
    for (Value read : SmallVector<Value>(sensitivity.getArrayRef()))
      if (isa<sim::RefType>(read.getType()) &&
          sim::getContainerElement(getReferenceElementType(read)))
        watchContents(read);
  // A write of the whole array covers its elements (9.2.2.2.1), and so does a
  // read.
  SmallVector<ContainerElement> elements;
  llvm::DenseSet<std::tuple<Value, uint64_t, int64_t, uint64_t, uint64_t>> seen;
  for (const ContainerElement &element : containerElements) {
    auto covers = [&](uint64_t offset, uint64_t width) {
      return element.offset >= offset && element.offset - offset < width;
    };
    auto writes = wholeContainerWrites.find(element.reference);
    if (writes != wholeContainerWrites.end() &&
        llvm::any_of(writes->second, [&](auto window) {
          return covers(window.first, window.second);
        }))
      continue;
    auto reads = sensitivityReadWindows.find(element.reference);
    if (reads == sensitivityReadWindows.end() ||
        llvm::none_of(reads->second, [&](const SensitivityRead &read) {
          return covers(read.offset, read.width);
        })) {
      // An element without a width is known only by its expression.
      if (element.width == 0 ||
          seen.insert({element.reference, element.offset, element.key,
                       element.low, element.width})
              .second)
        elements.push_back(element);
      continue;
    }
    Value array = getArray(element);
    if (!array)
      return emitError(function.getLoc())
             << "cannot wait for an element of this array here";
    watchContents(array);
  }
  // The runtime compares packed elements when their array changes. An
  // evaluator compares any other element.
  bool observesElements = false;
  if (!waitsForReports && observers.empty() &&
      llvm::all_of(elements, [](const ContainerElement &element) {
        return element.width != 0;
      })) {
    llvm::SetVector<Value> watched;
    for (const ContainerElement &element : elements) {
      Value array = getArray(element);
      if (!array)
        return emitError(function.getLoc())
               << "cannot wait for an element of this array here";
      watched.insert(array);
      sensitivity.insert(sim::SimManagedWatchOp::create(
          builder,
          element.select ? getSemanticLocation(element.select)
                         : function.getLoc(),
          sim::ManagedWatchType::get(function.getContext()), array,
          sim::ManagedWatchKind::Element,
          builder.getDenseI64ArrayAttr({element.key,
                                        static_cast<int64_t>(element.low),
                                        static_cast<int64_t>(element.width)})));
    }
    sensitivity.insert_range(watched);
  } else {
    for (const ContainerElement &element : elements) {
      Location location = element.select ? getSemanticLocation(element.select)
                                         : function.getLoc();
      if (failed(observe(element.reference, location, &element,
                         /*toBits=*/false)))
        return failure();
      observesElements = true;
    }
  }
  warnOmission(sensitivity.empty() && convertedReads.empty() &&
               observers.empty() && !waitsForReports);
  if (waitsForReports || !observers.empty()) {
    // Only a mixed wait that already needs a computed clause (such as a
    // queue element) has to sample the packed reads with that clause.
    for (Value read : convertedReads)
      if (failed(observe(read, function.getLoc(), nullptr, /*toBits=*/true)))
        return failure();
    emitReportedReadsWait(sensitivity.getArrayRef(), loopHeader, observers,
                          initials);
    return success();
  }
  if (sensitivity.empty() && convertedReads.empty()) {
    if (entryKind == sim::EntryKind::Continuous ||
        entryKind == sim::EntryKind::PortInput ||
        entryKind == sim::EntryKind::AlwaysComb ||
        entryKind == sim::EntryKind::AlwaysLatch) {
      // These units execute once when spawned. If every read is an elaborated
      // constant, or the value comes from a call without arguments such as
      // $time, there is no source transition that can trigger another
      // evaluation. always_comb and always_latch still retain their required
      // time-zero execution.
      sim::SimReturnOp::create(builder, function.getLoc(), ValueRange{});
      return success();
    }
    function.emitError("combinational process has no sensitivity capture");
    return failure();
  }
  bool ignoresOwnUpdates =
      excludesWrittenSensitivity && llvm::any_of(sensitivity, [](Value value) {
        return isa<sim::ManagedWatchType>(value.getType());
      });
  bool realBitsWait = watchesUnionRealBits(sensitivity.getArrayRef());
  if (!realBitsWait && watchesRealType(sensitivity.getArrayRef())) {
    if (entryKind == sim::EntryKind::Continuous ||
        entryKind == sim::EntryKind::PortInput ||
        entryKind == sim::EntryKind::PortOutput) {
      realBitsWait =
          llvm::any_of(roots,
                       [&](Operation *root) { return observesRealBits(root); }) ||
          function
              .walk([](Operation *op) {
                if (auto store = dyn_cast<sim::SimRefStoreOp>(op))
                  return sim::containsRealType(store.getValue().getType())
                             ? WalkResult::interrupt()
                             : WalkResult::advance();
                if (auto write = dyn_cast<sim::SimNetWriteOp>(op))
                  return sim::containsRealType(write.getValue().getType())
                             ? WalkResult::interrupt()
                             : WalkResult::advance();
                if (auto drive = dyn_cast<sim::SimDriverDriveOp>(op))
                  return sim::containsRealType(drive.getValue().getType())
                             ? WalkResult::interrupt()
                             : WalkResult::advance();
                if (auto inertial = dyn_cast<sim::SimDriverDriveInertialOp>(op))
                  return sim::containsRealType(inertial.getValue().getType())
                             ? WalkResult::interrupt()
                             : WalkResult::advance();
                if (auto update = dyn_cast<sim::SimContinuousUpdateOp>(op))
                  return llvm::any_of(update.getValues(), [](Value value) {
                           return sim::containsRealType(value.getType());
                         })
                             ? WalkResult::interrupt()
                             : WalkResult::advance();
                return WalkResult::advance();
              })
              .wasInterrupted();
    } else {
      realBitsWait = llvm::any_of(
          roots, [&](Operation *root) { return observesRealBits(root); });
    }
  }
  auto finishWait = [&](Operation *wait) {
    if (ignoresOwnUpdates)
      ::talos::schedule::set<schedule::metadata::ownUpdatesIgnoredWait>(
          wait, builder.getUnitAttr());
    if (watchesOwnWrites)
      ::talos::schedule::set<schedule::metadata::proceduralEventWait>(
          wait, builder.getUnitAttr());
    if (realBitsWait)
      ::talos::schedule::set<schedule::metadata::realBitsWait>(
          wait, builder.getUnitAttr());
    return success();
  };
  SmallVector<Value> nextValues;
  if (nextUdpInputs)
    nextValues.push_back(nextUdpInputs);
  if (nextUdpState)
    nextValues.push_back(nextUdpState);
  if (sensitivity.size() == 1 && convertedReads.empty())
    return finishWait(sim::SimSuspendChangeOp::create(
        builder, function.getLoc(), sensitivity.front(), nextValues,
        schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, loopHeader));
  SmallVector<int32_t> edges(sensitivity.size(),
                             static_cast<int32_t>(sim::EdgeKind::Change));
  SmallVector<Value> waitValues(sensitivity.getArrayRef());
  llvm::append_range(waitValues, convertedReads);
  edges.append(convertedReads.size(), sim::changeToBits);
  llvm::append_range(waitValues, nextValues);
  return finishWait(sim::SimSuspendAnyOp::create(
      builder, function.getLoc(), waitValues,
      builder.getDenseI32ArrayAttr(edges), schedule::ContinuationSiteAttr{},
      sim::EventRegionAttr{}, loopHeader));
}

bool UnitLowering::watchesRealType(ValueRange values) {
  auto typeHoldsReal = [](auto &&self, Type type) -> bool {
    if (sim::containsRealType(type))
      return true;
    if (Type element = sim::getContainerElement(type))
      return self(self, element);
    if (sim::isAggregateType(type)) {
      unsigned count = sim::getAggregateNumElements(type);
      if (isa<sim::PackedArrayType, sim::UnpackedArrayType>(type))
        return count != 0 && self(self, sim::getAggregateElementType(type, 0));
      for (unsigned i = 0; i != count; ++i)
        if (self(self, sim::getAggregateElementType(type, i)))
          return true;
    }
    return false;
  };
  return llvm::any_of(values, [&](Value value) {
    Type type = value.getType();
    if (auto ref = dyn_cast<sim::RefType>(type))
      return typeHoldsReal(typeHoldsReal, ref.getElementType());
    if (auto net = dyn_cast<sim::NetType>(type))
      return typeHoldsReal(typeHoldsReal, net.getElementType());
    if (auto driver = dyn_cast<sim::DriverType>(type))
      return typeHoldsReal(typeHoldsReal, driver.getElementType());
    if (auto argRef = dyn_cast<sim::ArgumentRefType>(type))
      return typeHoldsReal(typeHoldsReal, argRef.getElementType());
    if (auto watch = value.getDefiningOp<sim::SimManagedWatchOp>()) {
      Type inputType = watch.getInput().getType();
      if (auto managed = dyn_cast<sim::ManagedRefType>(inputType))
        return typeHoldsReal(typeHoldsReal, managed.getElementType());
      return typeHoldsReal(typeHoldsReal, inputType);
    }
    return false;
  });
}

bool UnitLowering::watchesUnionRealBits(ValueRange values) {
  auto isUnionBitView = [](Value value) {
    auto ref = dyn_cast<sim::RefType>(value.getType());
    if (!ref || isa<FloatType>(ref.getElementType()))
      return false;
    Value cursor = value;
    while (Operation *def = cursor.getDefiningOp()) {
      if (auto sub = dyn_cast<sim::SimRefSubelementOp>(def)) {
        Type parent = sub.getInput().getType().getElementType();
        if (auto choice = dyn_cast<sim::UnpackedUnionType>(parent);
            choice && !choice.getIsTagged() && sim::containsRealType(choice))
          return true;
        cursor = sub.getInput();
      } else if (auto ext = dyn_cast<sim::SimRefExtractOp>(def)) {
        cursor = ext.getInput();
      } else if (auto dyn = dyn_cast<sim::SimRefDynExtractOp>(def)) {
        cursor = dyn.getInput();
      } else if (auto arr = dyn_cast<sim::SimRefArrayElementOp>(def)) {
        cursor = arr.getInput();
      } else {
        break;
      }
    }
    return false;
  };
  return llvm::any_of(values, isUnionBitView);
}

bool UnitLowering::observesRealBits(Operation *root) const {
  if (!root)
    return false;
  return root
      ->walk([&](semantic::SVCallExpressionOp call) {
        if (call.getIsSystemCall()) {
          StringRef name = call.getCalleeName();
          if (name == "$realtobits" || name == "$shortrealtobits")
            return WalkResult::interrupt();
          return WalkResult::advance();
        }
        if (dpi::has<dpi::ImportId>(call))
          return WalkResult::interrupt();
        if (sim::has<sim::metadata::ClassVirtual>(call) &&
            snapshot.anyVirtualMethodObservesRealBits)
          return WalkResult::interrupt();
        if (auto callee = sim::get<sim::metadata::Callee>(call))
          if (const auto *info = snapshot.getCallable(callee);
              info && info->observesRealBits)
            return WalkResult::interrupt();
        if (auto vcallees =
                sim::get<sim::metadata::VirtualInterfaceCallees>(call))
          for (auto vc : vcallees.getAsRange<sim::VirtualInterfaceCalleeAttr>())
            if (const auto *info = snapshot.getCallable(vc.getCallee());
                info && info->observesRealBits)
              return WalkResult::interrupt();
        return WalkResult::advance();
      })
      .wasInterrupted();
}

} // namespace simlowering

namespace {

class TalosSimLowerUnitPass
    : public impl::TalosSimLowerUnitPassBase<TalosSimLowerUnitPass> {
public:
  TalosSimLowerUnitPass() = default;
  explicit TalosSimLowerUnitPass(OpPassManager cleanup)
      : cleanup(std::move(cleanup)) {}

  void getDependentDialects(DialectRegistry &registry) const override {
    TalosSimLowerUnitPassBase::getDependentDialects(registry);
    if (cleanup)
      cleanup->getDependentDialects(registry);
  }

  void runOnOperation() override {
    sim::SimFuncOp function = getOperation();
    // Only the original units run the fused pipeline. An outlined unit is
    // already lowered by its creator and joins the design after cleanup.
    if (sim::has<sim::metadata::Lowered>(function) ||
        function.getEntryKind() == sim::EntryKind::RootInitializer ||
        function.getBody().empty()) {
      if (cleanup && failed(runPipeline(*cleanup, function)))
        return signalPassFailure();
      return;
    }
    if (!isa_and_nonnull<sim::SimDesignOp>(function->getParentOp())) {
      function.emitError("unit lowering requires an enclosing design");
      return signalPassFailure();
    }
    auto inputs = getCachedParentAnalysis<simlowering::UnitLoweringInputs>(
        function->getParentOfType<ModuleOp>());
    if (!inputs) {
      function.emitError(
          "unit lowering requires talos-sim-prepare-unit-lowering");
      return signalPassFailure();
    }
    simlowering::UnitOutlines outlines;
    if (failed(lower(function, inputs->get(), outlines)) ||
        (cleanup && failed(runPipeline(*cleanup, function))))
      return signalPassFailure();
    if (outlines.before || outlines.after)
      inputs->get().saveOutlines(function, std::move(outlines));
  }

private:
  std::optional<OpPassManager> cleanup;

  LogicalResult lower(sim::SimFuncOp function,
                      const simlowering::UnitLoweringInputs &inputs,
                      simlowering::UnitOutlines &outlines) {
    simlowering::ScopedSemanticTypeIndex semanticTypeScope(
        inputs.semanticTypes);
    Block &entry = function.getBody().front();
    SmallVector<Operation *> sourceRoots;
    for (Operation &op : entry)
      if (isSemanticOp(&op) ||
          sim::has<sim::metadata::PreparedInitializer>(&op))
        sourceRoots.push_back(&op);
    // Drop the placeholder terminator before its producer so no operation is
    // erased while it still has a live SSA use.
    for (Operation &op : llvm::make_early_inc_range(entry))
      if (isa<sim::SimReturnOp>(op))
        op.erase();
    for (Operation &op : llvm::make_early_inc_range(entry))
      if (sim::has<sim::metadata::Placeholder>(&op))
        op.erase();

    simlowering::UnitLowering lowering(function, inputs);
    LogicalResult result = lowering.lower(sourceRoots);
    // Prepared defaults use SSA values within each ordered fragment. Drop
    // their stores before their value/ref producers after cloning the roots.
    for (Operation *source : llvm::reverse(sourceRoots))
      source->erase();
    if (failed(result)) {
      if (lowering.failedStatement)
        sim::set<sim::metadata::FailedStatement>(function,
                                                 *lowering.failedStatement);
      return failure();
    }
    outlines = std::move(lowering.outlines);
    sim::mark<sim::metadata::Lowered>(function);
    return success();
  }
};

} // namespace

std::unique_ptr<Pass> simlowering::createLowerUnitPass(OpPassManager cleanup) {
  return std::make_unique<TalosSimLowerUnitPass>(std::move(cleanup));
}

} // namespace talos
